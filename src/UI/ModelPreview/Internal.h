#pragma once

#include <DirectXMath.h>
#include <d3dcommon.h>
#include <wrl/client.h>

// Shared between the model loader (main thread), the offscreen renderer and the preview cache
// (render thread). Not part of the public UI API: see UI/ModelPreview.h.

namespace Krypton::UI::ModelPreview::Detail
{
	// One drawable piece of a model, pointing at the GPU buffers the game created for it.
	struct Surface
	{
		ID3D11Buffer*                   vertices{ nullptr };  // owned by the model root kept in Mesh
		ID3D11Buffer*                   indices{ nullptr };
		RE::NiPointer<RE::NiSourceTexture> diffuse;           // its GPU view may arrive a few frames later
		DirectX::XMFLOAT4X4             world{};              // model space, row vectors
		std::uint32_t                   stride{ 0 };
		std::uint32_t                   indexCount{ 0 };
		std::uint32_t                   uvOffset{ 0 };
		std::uint32_t                   normalOffset{ 0 };
		std::uint32_t                   colorOffset{ 0 };
		bool                            fullPrecision{ false };
		bool                            hasUV{ false };
		bool                            hasNormal{ false };
		bool                            hasColor{ false };
		float                           alphaRef{ -1.0f };  // cut-out threshold, -1 = opaque
		float                           uvTransform[4]{ 1.0f, 1.0f, 0.0f, 0.0f };
	};

	struct Mesh
	{
		RE::FormID                 formID{ 0 };
		RE::NiPointer<RE::NiNode>  root;  // keeps the GPU buffers alive; released on the main thread
		std::vector<Surface>       surfaces;
		RE::NiPoint3               boundMin{};
		RE::NiPoint3               boundMax{};
		std::uint32_t              triangles{ 0 };
		std::string                error;  // set when nothing can be shown
	};

	// Main thread: loads the base object's model and collects its surfaces. Never null; check
	// surfaces / error. The returned pointer must be destroyed on the main thread (see Release).
	Mesh* LoadMesh(RE::FormID a_base);

	// Any thread: hands the mesh to the main thread for destruction.
	void Release(Mesh* a_mesh);

	// Render thread.
	class Renderer
	{
	public:
		struct View
		{
			float yawDeg{ -55.0f };
			float pitchDeg{ 22.0f };
			float zoom{ 1.0f };  // >1 = closer
		};

		// Draws the mesh into a_target (RGBA8, cleared transparent). Restores the context state.
		// Returns false when a texture was not ready yet (the picture is still drawn, untextured parts white).
		bool Draw(ID3D11Device* a_device, ID3D11DeviceContext* a_ctx, const Mesh& a_mesh, ID3D11RenderTargetView* a_target,
			std::uint32_t a_size, const View& a_view);

		bool Failed() const { return failed_; }

	private:
		bool               Init(ID3D11Device* a_device);
		ID3D11InputLayout* Layout(ID3D11Device* a_device, const Surface& a_s);
		ID3D11DepthStencilView* Depth(ID3D11Device* a_device, std::uint32_t a_size);

		ID3D11Device*                                     device_{ nullptr };
		bool                                              ready_{ false };
		bool                                              failed_{ false };
		Microsoft::WRL::ComPtr<ID3D11VertexShader>                vs_;
		Microsoft::WRL::ComPtr<ID3D11PixelShader>                 ps_;
		Microsoft::WRL::ComPtr<ID3DBlob>                          vsCode_;
		Microsoft::WRL::ComPtr<ID3D11Buffer>                      cb_;
		Microsoft::WRL::ComPtr<ID3D11SamplerState>                sampler_;
		Microsoft::WRL::ComPtr<ID3D11RasterizerState>             raster_;
		Microsoft::WRL::ComPtr<ID3D11DepthStencilState>           depthState_;
		Microsoft::WRL::ComPtr<ID3D11BlendState>                  blend_;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>          white_;
		std::unordered_map<std::uint32_t, Microsoft::WRL::ComPtr<ID3D11InputLayout>> layouts_;
		std::unordered_map<std::uint32_t, std::pair<Microsoft::WRL::ComPtr<ID3D11Texture2D>, Microsoft::WRL::ComPtr<ID3D11DepthStencilView>>> depth_;
	};

	// ThumbCache.cpp: thumbnails saved between game starts (render thread reads, a worker writes).
	struct CachedThumb
	{
		std::uint32_t              side{ 0 };
		std::vector<std::uint32_t> pixels;  // RGBA, side x side
		RE::NiPoint3               size{};
		std::uint32_t              triangles{ 0 };
	};

	std::string                ThumbKey(RE::FormID a_base);  // "" when the object cannot be cached
	std::optional<CachedThumb> LoadThumb(const std::string& a_key, std::uint32_t a_side);
	void                       SaveThumb(const std::string& a_key, CachedThumb a_thumb);
	std::size_t                ClearThumbs();
}
