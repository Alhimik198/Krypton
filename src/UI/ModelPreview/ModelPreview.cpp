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
		constexpr int           kDiskLoadsPerFrame = 8;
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

			// A picture read from the thumbnail cache.
			bool Fill(ID3D11Device* a_device, const CachedThumb& a_t)
			{
				*this = {};
				D3D11_TEXTURE2D_DESC td{};
				td.Width = td.Height = a_t.side;
				td.MipLevels = td.ArraySize = 1;
				td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				td.SampleDesc.Count = 1;
				td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
				const D3D11_SUBRESOURCE_DATA init{ a_t.pixels.data(), a_t.side * 4u, 0 };
				if (FAILED(a_device->CreateTexture2D(&td, &init, &tex)) || FAILED(a_device->CreateRenderTargetView(tex.Get(), nullptr, &rtv)) ||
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
			bool                  diskChecked{ false };  // looked for a saved picture
			bool                  wantDisk{ false };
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
			// What the viewer image holds: drawn again only when the view or the model changes, or
			// textures were still loading (auto-turn at most ~30 times a second).
			Renderer::View                        drawnView;
			bool                                  viewerFinal{ false };
			std::chrono::steady_clock::time_point drawnAt{};

			ComPtr<ID3D11Texture2D> staging;  // reads finished thumbnails back for the disk cache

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

		// Copies a finished thumbnail to the CPU and hands it to the disk cache.
		void SaveToDisk(ID3D11Device* a_device, ID3D11DeviceContext* a_ctx, RE::FormID a_base, const Entry& a_e)
		{
			auto&      c = C();
			const auto key = ThumbKey(a_base);
			if (key.empty() || !a_e.thumb.tex) {
				return;
			}
			if (!c.staging) {
				D3D11_TEXTURE2D_DESC td{};
				td.Width = td.Height = kThumbSize;
				td.MipLevels = td.ArraySize = 1;
				td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				td.SampleDesc.Count = 1;
				td.Usage = D3D11_USAGE_STAGING;
				td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
				if (FAILED(a_device->CreateTexture2D(&td, nullptr, &c.staging))) {
					return;
				}
			}
			a_ctx->CopyResource(c.staging.Get(), a_e.thumb.tex.Get());
			D3D11_MAPPED_SUBRESOURCE map{};
			if (FAILED(a_ctx->Map(c.staging.Get(), 0, D3D11_MAP_READ, 0, &map))) {
				return;
			}
			CachedThumb t;
			t.side = kThumbSize;
			t.size = a_e.info.size;
			t.triangles = a_e.info.triangles;
			t.pixels.resize(static_cast<std::size_t>(kThumbSize) * kThumbSize);
			for (std::uint32_t y = 0; y < kThumbSize; ++y) {
				std::memcpy(t.pixels.data() + y * kThumbSize, static_cast<const std::uint8_t*>(map.pData) + y * map.RowPitch, kThumbSize * 4u);
			}
			a_ctx->Unmap(c.staging.Get(), 0);
			SaveThumb(key, std::move(t));
		}
	}

	ImTextureID Thumbnail(RE::FormID a_base)
	{
		if (a_base == 0) {
			return 0;
		}
		auto& e = Touch(a_base);
		if (!e.thumbFinal && e.state != State::kFailed) {
			if (!e.diskChecked) {
				e.wantDisk = true;  // a saved picture first
			} else {
				e.wantThumb = true;
				if (!e.mesh) {
					RequestMesh(a_base, e);
				}
			}
		}
		return e.thumbDrawn ? reinterpret_cast<ImTextureID>(e.thumb.srv.Get()) : 0;
	}

	std::size_t ClearSavedThumbnails()
	{
		C().entries.clear();
		return ClearThumbs();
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

		int diskBudget = kDiskLoadsPerFrame;
		for (auto& [id, e] : c.entries) {
			if (diskBudget <= 0) {
				break;
			}
			if (!e.wantDisk) {
				continue;
			}
			e.wantDisk = false;
			e.diskChecked = true;
			--diskBudget;
			if (const auto t = LoadThumb(ThumbKey(id), kThumbSize); t && e.thumb.Fill(a_device, *t)) {
				e.thumbDrawn = e.thumbFinal = true;
				if (!e.info.ready) {
					e.info.ready = true;
					e.info.size = t->size;
					e.info.triangles = t->triangles;
				}
			}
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
			if (texturesReady) {
				e.thumbFinal = true;
				SaveToDisk(a_device, a_ctx, id, e);
			} else if (++e.retries > kTextureRetries) {
				e.thumbFinal = true;  // textures never came: shown, but not saved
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
				const auto now = std::chrono::steady_clock::now();
				const auto& v = c.view;
				const auto& d = c.drawnView;
				const bool moved = v.yawDeg != d.yawDeg || v.pitchDeg != d.pitchDeg || v.zoom != d.zoom;
				const bool due = !c.autoTurn || now - c.drawnAt >= std::chrono::milliseconds(33);
				if (c.viewerShown != c.viewerBase || !c.viewerFinal || (moved && due)) {
					c.viewerFinal = c.renderer.Draw(a_device, a_ctx, *it->second.mesh, c.viewer.rtv.Get(), kViewerSize, c.view);
					c.viewerShown = c.viewerBase;
					c.drawnView = c.view;
					c.drawnAt = now;
				}
			}
		}
		Evict();
		++c.frame;
	}
}
