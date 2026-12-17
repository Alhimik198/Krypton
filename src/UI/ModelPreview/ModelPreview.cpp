#include "UI/ModelPreview.h"
#include "Core/MainTask.h"
#include "Internal.h"
#include "UI/Localization.h"
#include "UI/Theme.h"

// Cache of model previews. Models are loaded on the main thread one at a time (loading a NIF can
// take a few milliseconds), pictures are drawn on the render thread a few per frame, and the GPU
// model is dropped again once its thumbnail is final, so scrolling a long catalog stays smooth.

namespace Krypton::UI::ModelPreview
{
	namespace
	{
		using namespace Detail;
		using Microsoft::WRL::ComPtr;

		constexpr std::uint32_t kThumbSize = 160;
		constexpr std::uint32_t kViewerSize = 448;
		constexpr int           kLoadsInFlight = 2;
		constexpr int           kThumbsPerFrame = 3;
		constexpr int           kTextureRetries = 40;  // frames a thumbnail waits for streamed textures
		constexpr std::size_t   kMaxEntries = 700;

		struct Target
		{
			ComPtr<ID3D11Texture2D>          tex;
			ComPtr<ID3D11RenderTargetView>   rtv;
			ComPtr<ID3D11ShaderResourceView> srv;

			bool Ensure(ID3D11Device* a_device, std::uint32_t a_size)
			{
				if (rtv) {
					return true;
				}
				D3D11_TEXTURE2D_DESC td{};
				td.Width = td.Height = a_size;
				td.MipLevels = td.ArraySize = 1;
				td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				td.SampleDesc.Count = 1;
				td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
				if (FAILED(a_device->CreateTexture2D(&td, nullptr, &tex)) || FAILED(a_device->CreateRenderTargetView(tex.Get(), nullptr, &rtv)) ||
					FAILED(a_device->CreateShaderResourceView(tex.Get(), nullptr, &srv))) {
					*this = {};
					return false;
				}
				return true;
			}
		};

		enum class State
		{
			kIdle,
			kLoading,
			kReady,  // mesh held
			kFailed
		};

		struct Entry
		{
			State                 state{ State::kIdle };
			std::shared_ptr<Mesh> mesh;
			Info                  info;
			Target                thumb;
			bool                  thumbDrawn{ false };
			bool                  thumbFinal{ false };
			bool                  wantThumb{ false };
			int                   retries{ 0 };
			std::uint64_t         lastUsed{ 0 };
		};

		struct Cache
		{
			std::unordered_map<RE::FormID, Entry> entries;
			std::uint64_t                         frame{ 1 };
			int                                   loading{ 0 };
			Renderer                              renderer;

			RE::FormID       viewerBase{ 0 };
			std::uint64_t    viewerFrame{ 0 };
			RE::FormID       viewerShown{ 0 };
			Renderer::View   view;
			bool             autoTurn{ true };
			Target           viewer;

			std::mutex         deliverLock;  // main thread -> render thread
			std::vector<Mesh*> delivered;
		};

		Cache& C()
		{
			static Cache c;
			return c;
		}

		Entry& Touch(RE::FormID a_base)
		{
			auto& c = C();
			auto& e = c.entries[a_base];
			e.lastUsed = c.frame;
			return e;
		}

		void RequestMesh(RE::FormID a_base, Entry& a_e)
		{
			auto& c = C();
			if (a_e.state != State::kIdle || c.loading >= kLoadsInFlight) {
				return;
			}
			a_e.state = State::kLoading;
			++c.loading;
			Core::QueueMainTask([a_base]() {
				Mesh* mesh = LoadMesh(a_base);
				std::scoped_lock lk(C().deliverLock);
				C().delivered.push_back(mesh);
			});
		}

		void Deliver()
		{
			auto&              c = C();
			std::vector<Mesh*> got;
			{
				std::scoped_lock lk(c.deliverLock);
				got.swap(c.delivered);
			}
			for (Mesh* m : got) {
				--c.loading;
				auto& e = c.entries[m->formID];
				e.info.ready = true;
				e.info.triangles = m->triangles;
				e.info.size = m->boundMax - m->boundMin;
				if (m->surfaces.empty()) {
					e.info.failed = true;
					e.info.error = m->error;
					e.state = State::kFailed;
					Release(m);
					continue;
				}
				e.mesh = std::shared_ptr<Mesh>(m, &Release);
				e.state = State::kReady;
			}
		}

		void Evict()
		{
			auto& c = C();
			if (c.entries.size() <= kMaxEntries) {
				return;
			}
			std::erase_if(c.entries, [&](const auto& a_kv) {
				const auto& e = a_kv.second;
				return e.state != State::kLoading && a_kv.first != c.viewerBase && e.lastUsed + 300 < c.frame;
			});
		}
	}

	ImTextureID Thumbnail(RE::FormID a_base)
	{
		if (a_base == 0) {
			return 0;
		}
		auto& e = Touch(a_base);
		if (!e.thumbFinal && e.state != State::kFailed) {
			e.wantThumb = true;
			if (!e.mesh) {
				RequestMesh(a_base, e);
			}
		}
		return e.thumbDrawn ? reinterpret_cast<ImTextureID>(e.thumb.srv.Get()) : 0;
	}

	Info GetInfo(RE::FormID a_base)
	{
		const auto& entries = C().entries;
		const auto  it = entries.find(a_base);
		return it != entries.end() ? it->second.info : Info{};
	}

	void Viewer(RE::FormID a_base, float a_side)
	{
		auto& c = C();
		if (c.viewerBase != a_base) {
			c.viewerBase = a_base;
			c.view.zoom = 1.0f;
		}
		c.viewerFrame = c.frame;
		auto& e = Touch(a_base);
		if (!e.mesh) {
			RequestMesh(a_base, e);
		}

		ImGuiIO&     io = ImGui::GetIO();
		const ImVec2 p0 = ImGui::GetCursorScreenPos();
		const ImVec2 p1{ p0.x + a_side, p0.y + a_side };
		ImGui::InvisibleButton("##modelViewer", ImVec2(a_side, a_side));
		const bool hovered = ImGui::IsItemHovered();
		if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
			c.view.yawDeg -= io.MouseDelta.x * 0.5f;
			c.view.pitchDeg = std::clamp(c.view.pitchDeg + io.MouseDelta.y * 0.4f, -85.0f, 85.0f);
			c.autoTurn = false;
		}
		if (hovered) {
			ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
			if (io.MouseWheel != 0.0f) {
				c.view.zoom = std::clamp(c.view.zoom * (io.MouseWheel > 0.0f ? 1.15f : 1.0f / 1.15f), 0.4f, 6.0f);
			}
			if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
				c.view = {};
				c.autoTurn = true;
			}
		}
		if (c.autoTurn) {
			c.view.yawDeg += io.DeltaTime * 24.0f;
		}
		c.view.yawDeg = std::fmod(c.view.yawDeg, 360.0f);

		auto* dl = ImGui::GetWindowDrawList();
		dl->AddRectFilledMultiColor(p0, p1, IM_COL32(44, 48, 56, 255), IM_COL32(44, 48, 56, 255), IM_COL32(22, 24, 28, 255),
			IM_COL32(22, 24, 28, 255));
		if (c.viewerShown == a_base && c.viewer.srv && e.mesh) {
			dl->AddImage(reinterpret_cast<ImTextureID>(c.viewer.srv.Get()), p0, p1);
		} else {
			const char* text = e.state == State::kFailed ? Tr(e.info.error.c_str()) : Tr("Loading model...");
			const ImVec2 ts = ImGui::CalcTextSize(text, nullptr, false, a_side - 16.0f);
			dl->AddText(nullptr, 0.0f, ImVec2(p0.x + 8.0f, p0.y + (a_side - ts.y) * 0.5f), ImGui::GetColorU32(Theme::kMuted), text,
				nullptr, a_side - 16.0f);
		}
		dl->AddRect(p0, p1, ImGui::GetColorU32(ImGuiCol_Border));
		if (hovered) {
			ImGui::SetTooltip("%s", Tr("Drag to turn, wheel to zoom, double-click to reset."));
		}
	}

	void RenderPending(ID3D11Device* a_device, ID3D11DeviceContext* a_ctx)
	{
		auto& c = C();
		Deliver();
		if (!a_device || !a_ctx || c.renderer.Failed()) {
			++c.frame;
			return;
		}

		int budget = kThumbsPerFrame;
		for (auto& [id, e] : c.entries) {
			if (budget <= 0) {
				break;
			}
			if (!e.wantThumb || e.state != State::kReady || !e.mesh) {
				continue;
			}
			e.wantThumb = false;
			if (!e.thumb.Ensure(a_device, kThumbSize)) {
				continue;
			}
			--budget;
			const bool texturesReady = c.renderer.Draw(a_device, a_ctx, *e.mesh, e.thumb.rtv.Get(), kThumbSize, Renderer::View{});
			e.thumbDrawn = true;
			if (texturesReady || ++e.retries > kTextureRetries) {
				e.thumbFinal = true;
			}
		}

		// Meshes whose thumbnail is final and that the viewer does not show go back to the main thread.
		const bool viewerOn = c.viewerFrame + 1 >= c.frame;
		for (auto& [id, e] : c.entries) {
			if (e.state == State::kReady && e.thumbFinal && !(viewerOn && id == c.viewerBase)) {
				e.mesh.reset();
				e.state = State::kIdle;
			}
		}

		if (viewerOn) {
			const auto it = c.entries.find(c.viewerBase);
			if (it != c.entries.end() && it->second.mesh && c.viewer.Ensure(a_device, kViewerSize)) {
				c.renderer.Draw(a_device, a_ctx, *it->second.mesh, c.viewer.rtv.Get(), kViewerSize, c.view);
				c.viewerShown = c.viewerBase;
			}
		}
		Evict();
		++c.frame;
	}
}
