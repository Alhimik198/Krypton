#include "UI/OverlayRenderer.h"
#include "Core/MainTask.h"
#include "Core/PerfMonitor.h"
#include "Preview/PreviewSession.h"
#include "Runtime/EffectCommon.h"
#include "Runtime/EffectShaderEngine.h"
#include "Runtime/EnbLightEngine.h"
#include "Runtime/MaterialOverrideEngine.h"
#include "Runtime/Reference3DRefresher.h"
#include "Runtime/SoundAttachEngine.h"
#include "Runtime/TransformOverrideEngine.h"
#include "Runtime/VfxAttachEngine.h"
#include "UI/InspectorUI.h"
#include "UI/PanelRegistry.h"
#include "UI/Settings.h"
#include "UI/Widgets.h"
#include "UI/Theme.h"
#include "UI/TransformGizmo.h"
#include "Building/BuildMode.h"
#include "Building/PlacementStore.h"
#include "UI/BuildUI.h"
#include "UI/ViewModesUI.h"
#include "Vision/VisionConfig.h"
#include "UI/ModelPreview.h"
#include "UI/ScriptPointer.h"
#include "UI/UiItems.h"
#include "API/SpfBridge.h"
#include "Utils/FormUtils.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace Krypton::UI
{
	namespace
	{
		// View modes kept on with the panel closed: only while the world itself is on screen.
		bool ViewModesInGame()
		{
			if (!Vision::VisionConfig::GetSingleton()->IsHudOverlayActive()) {
				return false;
			}
			auto* ui = RE::UI::GetSingleton();
			return ui && !ui->GameIsPaused() && !ui->IsMenuOpen(RE::MainMenu::MENU_NAME) && !ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
		}

		void DrawTargetHighlight(const Preview::SessionSnapshot& a_snap, float a_viewW, float a_viewH)
		{
			if (!a_snap.active || !a_snap.hasTargetWorldPos || a_viewW <= 1.0f || a_viewH <= 1.0f) {
				return;
			}

			auto* cam = RE::Main::WorldRootCamera();
			if (!cam) {
				return;
			}

			float sx = 0.0f;
			float sy = 0.0f;
			float sz = 0.0f;
			if (!RE::NiCamera::WorldPtToScreenPt3(cam->GetRuntimeData().worldToCam, cam->GetRuntimeData2().port,
					a_snap.targetWorldPos, sx, sy, sz, 1e-5f)) {
				return;
			}
			if (sz <= 0.0f || sx < -0.05f || sx > 1.05f || sy < -0.05f || sy > 1.05f) {
				return;
			}

			const float px = sx * a_viewW;
			const float py = (1.0f - sy) * a_viewH;

			const bool dirty = a_snap.isDirty || a_snap.meshDirty;
			const ImU32 ringCol = dirty ? Theme::kTargetWarnCol32 :
										  (a_snap.report.isBosSwapped ? Theme::kTargetGoodCol32 : Theme::kTargetRingCol32);

			ImDrawList* bg = ImGui::GetBackgroundDrawList();
			bg->AddCircle(ImVec2(px, py), 14.0f, IM_COL32(0, 0, 0, 185), 24, 3.5f);
			bg->AddCircle(ImVec2(px, py), 14.0f, ringCol, 24, 2.0f);
			bg->AddCircleFilled(ImVec2(px, py), 3.0f, ringCol, 12);

			const auto& baseName = a_snap.report.objectDisplayName;
			std::string tag = a_snap.rayHitCount > 1 ?
								  std::format("{} [{}/{}]", baseName, a_snap.rayHitIndex + 1, a_snap.rayHitCount) :
								  baseName;
			if (!tag.empty()) {
				const ImVec2 textSize = ImGui::CalcTextSize(tag.c_str());
				const ImVec2 boxMin(px - textSize.x * 0.5f - 7.0f, py - 24.0f - textSize.y - 6.0f);
				const ImVec2 boxMax(px + textSize.x * 0.5f + 7.0f, py - 20.0f);
				bg->AddRectFilled(boxMin, boxMax, IM_COL32(17, 18, 20, 225), 5.0f);
				bg->AddRect(boxMin, boxMax, ringCol, 5.0f, 0, 1.2f);
				bg->AddText(ImVec2(boxMin.x + 7.0f, boxMin.y + 3.0f), ringCol, tag.c_str());
			}
		}
	}

	OverlayRenderer* OverlayRenderer::GetSingleton()
	{
		static OverlayRenderer instance;
		return &instance;
	}

	OverlayRenderer::ScopedContext::ScopedContext(ImGuiContext* a_ours)
	{
		if (!a_ours) {
			return;
		}
		previous_ = ImGui::GetCurrentContext();
		if (previous_ != a_ours) {
			ImGui::SetCurrentContext(a_ours);
			switched_ = true;
		}
	}

	OverlayRenderer::ScopedContext::~ScopedContext()
	{
		if (switched_) {
			ImGui::SetCurrentContext(previous_);
		}
	}

	void OverlayRenderer::Install()
	{
		if (hookInstalled_) {
			return;
		}

		try {
			REL::Relocation<std::uintptr_t> target{ RELOCATION_ID(75461, 77246), 0x9 };
			if (*reinterpret_cast<const std::uint8_t*>(target.address()) != 0xE8) {
				logger::error("[OverlayRenderer] Renderer::End+0x9 is not a CALL (byte 0x{:02X}); overlay disabled.",
					*reinterpret_cast<const std::uint8_t*>(target.address()));
				return;
			}
			EndFrameHook::orig = SKSE::GetTrampoline().write_call<5>(target.address(), EndFrameHook::thunk);
			hookInstalled_ = true;

			logger::info("[OverlayRenderer] Hooked BSGraphics::Renderer::End+0x9 (call at 0x{:X}).", target.address());
		} catch (const std::exception& e) {
			logger::error("[OverlayRenderer] Install exception: {}", e.what());
		} catch (...) {
			logger::error("[OverlayRenderer] Install unknown exception");
		}
	}

	void OverlayRenderer::SetFreeLook(bool a_on)
	{
		if (freeLook_.exchange(a_on) == a_on) {
			return;
		}
		if (visible_.load()) {
			LockGameControls(!a_on);
		}
	}

	void OverlayRenderer::SetVisible(bool a_visible)
	{
		const bool was = visible_.exchange(a_visible);
		if (!a_visible) {
			freeLook_.store(false);
		}
		pendingWheel_.store(0.0f);
		if (a_visible && !was) {
			diagRequested_.store(true);
			PanelRegistry::GetSingleton()->OnPanelOpened();
		} else if (!a_visible) {
			TransformGizmo::GetSingleton()->ResetDrag();
			Building::BuildMode::GetSingleton()->SetActive(false);  // hides the preview model
			if (was && imguiInitialized_ && imguiContext_) {
				// Persist the window layout when the panel closes instead of waiting for ImGui's timer.
				ScopedContext ctx(imguiContext_);
				SaveUiIniAsync();
			}
		}
	}

	void OverlayRenderer::SaveUiIniAsync()
	{
		if (uiIniPath_.empty()) {
			return;
		}
		std::size_t len = 0;
		const char* data = ImGui::SaveIniSettingsToMemory(&len);
		if (!data || len == 0) {
			return;
		}
		std::thread([path = uiIniPath_, text = std::string(data, len)]() {
			static std::mutex s_writeMutex;
			std::scoped_lock  lk(s_writeMutex);
			auto              tmp = path;
			tmp += ".tmp";
			{
				std::ofstream ofs(tmp, std::ios::trunc | std::ios::binary);
				if (!ofs.is_open()) {
					return;
				}
				ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
				if (!ofs.good()) {
					return;
				}
			}
			std::error_code ec;
			std::filesystem::rename(tmp, path, ec);
			if (ec) {
				std::filesystem::remove(tmp, ec);
			}
		}).detach();
	}

	void OverlayRenderer::AddMouseWheel(float a_delta)
	{
		float expected = pendingWheel_.load(std::memory_order_relaxed);
		while (!pendingWheel_.compare_exchange_weak(expected, expected + a_delta, std::memory_order_relaxed)) {
		}
	}

	void OverlayRenderer::LockGameControls(bool a_lock)
	{
		auto* cm = RE::ControlMap::GetSingleton();
		if (!cm) {
			return;
		}

		using UEFlag = RE::UserEvents::USER_EVENT_FLAG;
		constexpr std::uint32_t kBlockMask =
			static_cast<std::uint32_t>(UEFlag::kMovement) |
			static_cast<std::uint32_t>(UEFlag::kLooking) |
			static_cast<std::uint32_t>(UEFlag::kActivate) |
			static_cast<std::uint32_t>(UEFlag::kMenu) |
			static_cast<std::uint32_t>(UEFlag::kConsole) |
			static_cast<std::uint32_t>(UEFlag::kPOVSwitch) |
			static_cast<std::uint32_t>(UEFlag::kFighting) |
			static_cast<std::uint32_t>(UEFlag::kSneaking) |
			static_cast<std::uint32_t>(UEFlag::kMainFour) |
			static_cast<std::uint32_t>(UEFlag::kWheelZoom) |
			static_cast<std::uint32_t>(UEFlag::kJumping);

		if (a_lock) {
			const auto enabled = cm->GetRuntimeData().enabledControls.underlying();
			const auto toDisable = enabled & kBlockMask;
			if (toDisable != 0) {
				cm->ToggleControls(static_cast<UEFlag>(toDisable), false, true);
				disabledControlFlags_ |= toDisable;
			}
		} else {
			if (disabledControlFlags_ != 0) {
				cm->ToggleControls(static_cast<UEFlag>(disabledControlFlags_), true, true);
				disabledControlFlags_ = 0;
			}
		}
	}

	void OverlayRenderer::ResetGameControlsOnLoad()
	{
		visible_.store(false);
		pendingWheel_.store(0.0f);
		disabledControlFlags_ = 0;
		TransformGizmo::GetSingleton()->ResetDrag();
	}

	void OverlayRenderer::LogDiagnostics(const char* a_stage)
	{
		const ImGuiIO& io = ImGui::GetIO();
		logger::info("[OverlayRenderer] DIAG ({}): frames={}, renders={}, visible={}, "
					 "displaySize={}x{}, target={}x{}, fallbackRTV={}, lastVtx={}, fonts={}",
			a_stage,
			frameCount_.load(),
			renderCount_.load(),
			visible_.load(),
			io.DisplaySize.x, io.DisplaySize.y,
			targetWidth_, targetHeight_,
			usedFallbackRTV_,
			lastVtxCount_,
			io.Fonts && io.Fonts->IsBuilt());
	}

	bool OverlayRenderer::InitImGui()
	{
		if (imguiInitialized_) {
			return true;
		}
		constexpr int kMaxImGuiInitFailures = 5;
		if (imguiInitFailures_ >= kMaxImGuiInitFailures) {
			return false;
		}

		auto* data = RE::BSGraphics::Renderer::GetRendererDataSingleton();
		if (!data) {
			return false;
		}

		device_ = reinterpret_cast<ID3D11Device*>(data->forwarder);
		context_ = reinterpret_cast<ID3D11DeviceContext*>(data->context);
		hwnd_ = reinterpret_cast<HWND>(data->renderWindows[0].hWnd);

		if (!device_ || !context_ || !hwnd_ || !::IsWindow(hwnd_)) {
			logger::error("[OverlayRenderer] RendererData incomplete (device={}, context={}, hwnd={}).",
				device_ != nullptr, context_ != nullptr, hwnd_ != nullptr);
			return false;
		}

		IMGUI_CHECKVERSION();
		imguiContext_ = ImGui::CreateContext();

		ScopedContext ctx(imguiContext_);

		ImGuiIO& io = ImGui::GetIO();
		static std::string s_uiIniPath;
		{
			const auto uiIniFs = Runtime::GetKryptonSettingsDir() / "Krypton_UI.ini";
			std::error_code dirEc;
			if (uiIniFs.has_parent_path()) {
				std::filesystem::create_directories(uiIniFs.parent_path(), dirEc);
			}
			s_uiIniPath = FormUtils::PathToUtf8(uiIniFs);
			uiIniPath_ = uiIniFs;
			// IniFilename stays null: ImGui would otherwise write the file synchronously inside NewFrame()
			// (every 5 s after a window moves), which stalls the frame on MO2's virtual file system.
			// The layout is saved from a worker thread instead (SaveUiIniAsync).
			io.IniFilename = nullptr;
			if (std::filesystem::exists(uiIniFs, dirEc)) {
				ImGui::LoadIniSettingsFromDisk(s_uiIniPath.c_str());
			}
		}
		io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;

		constexpr const char* fontPath = "C:\\Windows\\Fonts\\segoeui.ttf";
		std::error_code       ec;
		if (std::filesystem::exists(fontPath, ec)) {
			// Cyrillic + typographic punctuation used by the translations (dashes, quotes, ellipsis, No. sign, arrows).
			static ImVector<ImWchar> s_ranges;
			if (s_ranges.empty()) {
				ImFontGlyphRangesBuilder builder;
				builder.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
				static constexpr ImWchar kExtra[] = { 0x2010, 0x2044, 0x2116, 0x2116, 0x2190, 0x21FF, 0x2022, 0x2022, 0 };
				builder.AddRanges(kExtra);
				builder.BuildRanges(&s_ranges);
			}
			io.Fonts->AddFontFromFileTTF(fontPath, 18.0f, nullptr, s_ranges.Data);
		} else {
			io.Fonts->AddFontDefault();
		}

		Theme::ApplyKryptonStyle(ImGui::GetStyle());

		const bool win32Ok = ImGui_ImplWin32_Init(hwnd_);
		if (!win32Ok || !ImGui_ImplDX11_Init(device_, context_)) {
			// Tear the half-built context down; otherwise every frame would leak a new ImGuiContext.
			if (win32Ok) {
				ImGui_ImplWin32_Shutdown();
			}
			ImGui::DestroyContext(imguiContext_);
			imguiContext_ = nullptr;
			++imguiInitFailures_;
			logger::error("[OverlayRenderer] ImGui backend initialisation failed (attempt {}/{}).{}",
				imguiInitFailures_, kMaxImGuiInitFailures,
				imguiInitFailures_ >= kMaxImGuiInitFailures ? " Giving up: the overlay stays off this session." : "");
			return false;
		}

		if (!origWndProc_) {
			origWndProc_ = reinterpret_cast<WNDPROC>(
				::SetWindowLongPtrW(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(WndProcHook)));
		}

		imguiInitialized_ = true;
		logger::info("[OverlayRenderer] ImGui initialized from RendererData (HWND=0x{:X}, device=0x{:X}, window={}x{}).",
			reinterpret_cast<std::uintptr_t>(hwnd_),
			reinterpret_cast<std::uintptr_t>(device_),
			data->renderWindows[0].windowWidth,
			data->renderWindows[0].windowHeight);
		return true;
	}

	void OverlayRenderer::RenderFrame()
	{
		if (!imguiInitialized_ || !context_) {
			return;
		}

		ID3D11RenderTargetView* boundRTV = nullptr;
		ID3D11DepthStencilView* boundDSV = nullptr;
		context_->OMGetRenderTargets(1, &boundRTV, &boundDSV);

		usedFallbackRTV_ = false;
		ID3D11RenderTargetView* fallbackRTV = nullptr;
		if (!boundRTV) {
			if (auto* data = RE::BSGraphics::Renderer::GetRendererDataSingleton(); data) {
				fallbackRTV = reinterpret_cast<ID3D11RenderTargetView*>(data->renderWindows[0].renderView);
			}
			if (!fallbackRTV) {
				if (boundDSV) {
					boundDSV->Release();
				}
				return;
			}
			usedFallbackRTV_ = true;
			context_->OMSetRenderTargets(1, &fallbackRTV, nullptr);
		}

		UINT width = 0;
		UINT height = 0;
		if (ID3D11Resource* resource = nullptr; true) {
			auto* rtvForSize = boundRTV ? boundRTV : fallbackRTV;
			rtvForSize->GetResource(&resource);
			if (resource) {
				ID3D11Texture2D* texture = nullptr;
				if (SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture))) && texture) {
					D3D11_TEXTURE2D_DESC desc{};
					texture->GetDesc(&desc);
					width = desc.Width;
					height = desc.Height;
					texture->Release();
				}
				resource->Release();
			}
		}
		if (width == 0 || height == 0) {
			if (auto* data = RE::BSGraphics::Renderer::GetRendererDataSingleton(); data) {
				width = static_cast<UINT>(data->renderWindows[0].windowWidth);
				height = static_cast<UINT>(data->renderWindows[0].windowHeight);
			}
		}
		if (width == 0 || height == 0) {
			if (boundRTV) {
				boundRTV->Release();
			}
			if (boundDSV) {
				boundDSV->Release();
			}
			return;
		}
		targetWidth_ = width;
		targetHeight_ = height;

		{
			ScopedContext ctx(imguiContext_);

			ImGuiIO&   io = ImGui::GetIO();
			const bool visible = visible_.load();
			const bool freeLook = freeLook_.load();
			// Another overlay (The Elder Python Scrolls) draws above Krypton and says with this property of the
			// game's window that the mouse is over a window of its own.
			const bool covered = ::GetPropW(hwnd_, L"SPF_MouseOverWindow") != nullptr;
			bool       hasFocus = (::GetForegroundWindow() == hwnd_) && !freeLook && !covered;
			io.MouseDrawCursor = visible && !freeLook && !covered;
			io.FontGlobalScale = Settings::GetSingleton()->Get().uiScale;

			ImGui_ImplDX11_NewFrame();
			ImGui_ImplWin32_NewFrame();
			io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));

			UiItems::GetSingleton()->BeginFrame();
			if (ScriptPointer::GetSingleton()->Drive(io, visible && !freeLook, hwnd_)) {
				hasFocus = true;  // a script has the pointer: the scene answers to it, the real mouse is left out
				pendingWheel_.store(0.0f);
			} else if (visible && hasFocus) {
				POINT cursor{};
				RECT  client{};
				if (::GetCursorPos(&cursor) && ::ScreenToClient(hwnd_, &cursor) && ::GetClientRect(hwnd_, &client)) {
					const float clientW = static_cast<float>(client.right - client.left);
					const float clientH = static_cast<float>(client.bottom - client.top);
					if (clientW > 0.0f && clientH > 0.0f) {
						const float scaleX = static_cast<float>(width) / clientW;
						const float scaleY = static_cast<float>(height) / clientH;
						io.AddMousePosEvent(static_cast<float>(cursor.x) * scaleX,
							static_cast<float>(cursor.y) * scaleY);
					}
				}
				io.AddMouseButtonEvent(0, (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
				io.AddMouseButtonEvent(1, (::GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
				io.AddMouseButtonEvent(2, (::GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0);

				const float wheel = pendingWheel_.exchange(0.0f);
				if (wheel != 0.0f) {
					io.AddMouseWheelEvent(0.0f, wheel);
				}
			} else {
				const float wheel = pendingWheel_.exchange(0.0f);
				if (wheel != 0.0f && visible && freeLook && Building::BuildMode::GetSingleton()->IsActive()) {
					io.AddMouseWheelEvent(0.0f, wheel);  // turns the object in hand
				}
				io.AddMouseButtonEvent(0, false);
				io.AddMouseButtonEvent(1, false);
				io.AddMouseButtonEvent(2, false);
			}

			ImGui::NewFrame();

			const auto snap = Preview::PreviewSession::GetSingleton()->GetSnapshot();
			if (visible) {
				DrawTargetHighlight(snap, io.DisplaySize.x, io.DisplaySize.y);
			}
			ViewModes::Draw(snap, io.DisplaySize.x, io.DisplaySize.y, visible);
			BuildOverlay::Draw(io.DisplaySize.x, io.DisplaySize.y);

			InspectorUI::Render();
			if (visible) {
				BuildSave::DrawDialog();
			}

			// A text field that still has the focus (the catalog's search) must not block the scene while
			// building: the object in hand would not follow the mouse and the first click would be lost.
			const bool building = Building::BuildMode::GetSingleton()->IsActive();
			const bool typingOnly = building && io.WantTextInput && !ImGui::IsMouseDown(ImGuiMouseButton_Left);
			const bool overUi = io.WantCaptureMouse ||
			                    ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) ||
			                    ImGui::IsAnyItemHovered() ||
			                    (ImGui::IsAnyItemActive() && !typingOnly && !(building && ImGui::IsMouseClicked(ImGuiMouseButton_Left))) ||
			                    Widgets::IsDialogOpen();
			mouseOverUi_.store(overUi);
			const bool canInteractScene = visible && hasFocus && !overUi;

			// Build mode owns the scene's clicks and wheel while it is on (no gizmo, no picking).
			if (building) {
				Building::BuildMode::GetSingleton()->Frame(io.MousePos.x, io.MousePos.y, io.DisplaySize.x, io.DisplaySize.y, canInteractScene,
					visible && freeLook);
				BuildHud::Draw();
				BuildQuick::Draw();
			}

			const bool gizmoCaptured = visible && !building && TransformGizmo::GetSingleton()->RenderAndHandleInput(
				snap, io.DisplaySize.x, io.DisplaySize.y, canInteractScene);

			// Clicking anywhere in the 3D scene outside the panel and gizmo inspects the object under the cursor.
			if (canInteractScene && !gizmoCaptured && !building) {
				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
					const float mx = io.MousePos.x;
					const float my = io.MousePos.y;
					const float vw = io.DisplaySize.x;
					const float vh = io.DisplaySize.y;
					if (mx >= 0.0f && my >= 0.0f && mx <= vw && my <= vh) {
						// Sound markers and lights without a model cannot be hit by the picking ray.
						const auto marker = ViewModes::MarkerAt(mx, my);
						InspectorUI::GuardedSwitch(snap, [mx, my, vw, vh, marker]() {
							if (marker != 0) {
								Preview::PreviewSession::GetSingleton()->InspectByRefSpec(FormUtils::FormatHexFormID(marker));
								PanelRegistry::GetSingleton()->OnSceneClick();
								return;
							}
							Core::QueueMainTask([mx, my, vw, vh]() {
								Preview::PreviewSession::GetSingleton()->InspectAtScreenPoint(mx, my, vw, vh);
								PanelRegistry::GetSingleton()->OnSceneClick();
							});
						});
					}
				}
				if (io.MouseWheel != 0.0f && snap.rayHitCount > 1) {
					const int step = io.MouseWheel > 0.0f ? -1 : 1;
					InspectorUI::GuardedSwitch(snap, [step]() {
						Core::QueueMainTask([step]() {
							Preview::PreviewSession::GetSingleton()->CycleRayHit(step);
						});
					});
				}
			}

			if (visible) {
				Widgets::DrawToasts();
			}
			ScriptPointer::GetSingleton()->Read();
			UiItems::GetSingleton()->EndFrame();
			ImGui::Render();
			ModelPreview::RenderPending(device_, context_);  // pictures used by this frame's draw data

			if (io.WantSaveIniSettings) {
				io.WantSaveIniSettings = false;
				SaveUiIniAsync();
			}

			const auto* drawData = ImGui::GetDrawData();
			lastVtxCount_ = drawData ? drawData->TotalVtxCount : -1;
			if (drawData) {
				ImGui_ImplDX11_RenderDrawData(const_cast<ImDrawData*>(drawData));
			}

			const auto frame = renderCount_.fetch_add(1) + 1;
			if (frame == 1 || diagRequested_.exchange(false)) {
				lastDiagFrame_ = frame;
				LogDiagnostics("RenderFrame");
			}
		}

		if (boundRTV) {
			context_->OMSetRenderTargets(1, &boundRTV, boundDSV);
			boundRTV->Release();
		} else if (usedFallbackRTV_) {
			context_->OMSetRenderTargets(0, nullptr, nullptr);
		}
		if (boundDSV) {
			boundDSV->Release();
		}
	}

	void OverlayRenderer::EndFrameHook::thunk(std::uint32_t a_windowID)
	{
		auto* self = GetSingleton();
		if (!self->active_.load(std::memory_order_acquire)) {
			orig(a_windowID);
			return;
		}
		self->frameCount_.fetch_add(1, std::memory_order_relaxed);

		Core::PerfMonitor::GetSingleton()->OnFrame();
		std::optional<Core::PerfMonitor::ScopedHook> overlayTimer;
		overlayTimer.emplace(Core::PerfMonitor::Hook::Overlay);

		Runtime::Reference3DRefresher::GetSingleton()->OnFrameTick();

		const auto now = std::chrono::steady_clock::now();
		if (now - self->lastAnimTick_ >= std::chrono::milliseconds(50)) {
			self->lastAnimTick_ = now;
			if (Runtime::EnbLightEngine::GetSingleton()->HasAnimatedLights() &&
				!self->animTickPending_.exchange(true, std::memory_order_acq_rel)) {
				const float elapsed = std::chrono::duration<float>(now - self->effectStartTime_).count();
				Core::QueueMainTask([self, elapsed]() {
					Runtime::EnbLightEngine::GetSingleton()->OnAnimationTick(elapsed);
					self->animTickPending_.store(false, std::memory_order_release);
				});
			}
		}

		// UV scrolling: every frame, so the motion is smooth.
		if (Runtime::MaterialOverrideEngine::GetSingleton()->HasScrolling() &&
			!self->scrollTickPending_.exchange(true, std::memory_order_acq_rel)) {
			const float elapsed = std::chrono::duration<float>(now - self->effectStartTime_).count();
			Core::QueueMainTask([self, elapsed]() {
				Runtime::MaterialOverrideEngine::GetSingleton()->OnScrollTick(elapsed);
				self->scrollTickPending_.store(false, std::memory_order_release);
			});
		}

		if (Runtime::MaterialOverrideEngine::GetSingleton()->IsFlashing() &&
			!self->flashTickPending_.exchange(true, std::memory_order_acq_rel)) {
			Core::QueueMainTask([self]() {
				Runtime::MaterialOverrideEngine::GetSingleton()->TickFlash();
				self->flashTickPending_.store(false, std::memory_order_release);
			});
		}

		static std::atomic<bool> s_mutePending{ false };
		static auto              s_lastMute = now;
		if (now - s_lastMute >= std::chrono::milliseconds(100) && Runtime::SoundAttachEngine::GetSingleton()->HasMutes() &&
			!s_mutePending.exchange(true)) {
			s_lastMute = now;
			Core::QueueMainTask([]() {
				Runtime::SoundAttachEngine::GetSingleton()->EnforceMutes();
				s_mutePending.store(false);
			});
		}

		static std::atomic<bool> s_holdPending{ false };
		if (Runtime::TransformOverrideEngine::GetSingleton()->HasHolds() && !s_holdPending.exchange(true)) {
			Core::QueueMainTask([]() {
				Runtime::TransformOverrideEngine::GetSingleton()->TickHolds();
				s_holdPending.store(false);
			});
		}

		if (Building::PlacementStore::GetSingleton()->HasFresh() && now - self->lastFreshTick_ >= std::chrono::milliseconds(150)) {
			self->lastFreshTick_ = now;
			Core::QueueMainTask([]() { Building::PlacementStore::GetSingleton()->TickFresh(); });
		}

		if (now - self->lastCondTick_ >= std::chrono::milliseconds(1000)) {
			self->lastCondTick_ = now;
			const bool anyCond =
				Runtime::EnbLightEngine::GetSingleton()->HasConditionedLights() ||
				Runtime::MaterialOverrideEngine::GetSingleton()->HasConditionedRules() ||
				Runtime::VfxAttachEngine::GetSingleton()->HasConditionedRules() ||
				Runtime::EffectShaderEngine::GetSingleton()->HasConditionedRules() ||
				Runtime::SoundAttachEngine::GetSingleton()->HasActiveSounds() ||
				Runtime::SoundAttachEngine::GetSingleton()->HasConditionedRules();
			if (anyCond && !self->condTickPending_.exchange(true, std::memory_order_acq_rel)) {
				Core::QueueMainTask([self]() {
					Runtime::EnbLightEngine::GetSingleton()->OnConditionTick();
					Runtime::MaterialOverrideEngine::GetSingleton()->OnConditionTick();
					Runtime::VfxAttachEngine::GetSingleton()->OnConditionTick();
					Runtime::EffectShaderEngine::GetSingleton()->OnConditionTick();
					Runtime::SoundAttachEngine::GetSingleton()->OnHygieneAndConditionTick();
					self->condTickPending_.store(false, std::memory_order_release);
				});
			}
		}

		try {
			if (!self->imguiInitialized_) {
				self->InitImGui();
			}
			API::SpfBridge::DrainRender();
			const bool panelOpen = self->IsVisible();
			const bool onScreen = panelOpen || ViewModesInGame();
			ViewModes::Tick(panelOpen, onScreen);
			if (self->imguiInitialized_ && onScreen) {
				self->RenderFrame();
			}
		} catch (const std::exception& e) {
			logger::error("[OverlayRenderer] Render exception: {}", e.what());
		} catch (...) {
		}

		overlayTimer.reset();  // the game's own Renderer::End is not Krypton's cost
		orig(a_windowID);
	}

	LRESULT CALLBACK OverlayRenderer::WndProcHook(HWND a_hwnd, UINT a_msg, WPARAM a_wParam, LPARAM a_lParam)
	{
		auto* self = GetSingleton();

		if (self->imguiInitialized_ && self->visible_.load()) {
			// Mouse wheel is sourced exclusively from DirectInput in HotkeyManager to avoid double-scrolling.
			if (a_msg == WM_MOUSEWHEEL || a_msg == WM_MOUSEHWHEEL) {
				return TRUE;
			}

			// While a script has the pointer the real mouse and keyboard reach neither the panel nor the game.
			if (!ScriptPointer::GetSingleton()->Held()) {
				ScopedContext ctx(self->imguiContext_);
				if (ImGui_ImplWin32_WndProcHandler(a_hwnd, a_msg, a_wParam, a_lParam)) {
					return TRUE;
				}
			}

			switch (a_msg) {
			case WM_MOUSEMOVE:
			case WM_LBUTTONDOWN:
			case WM_LBUTTONUP:
			case WM_LBUTTONDBLCLK:
			case WM_RBUTTONDOWN:
			case WM_RBUTTONUP:
			case WM_MBUTTONDOWN:
			case WM_MBUTTONUP:
			case WM_CHAR:
			case WM_KEYDOWN:
			case WM_KEYUP:
				return TRUE;
			default:
				break;
			}
		}

		if (a_msg == WM_KILLFOCUS && self->imguiInitialized_) {
			ScopedContext ctx(self->imguiContext_);
			ImGui::GetIO().ClearInputKeys();
		}

		return ::CallWindowProcW(origWndProc_, a_hwnd, a_msg, a_wParam, a_lParam);
	}
}
