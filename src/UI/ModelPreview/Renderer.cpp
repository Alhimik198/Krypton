#include "Internal.h"

#include <d3dcompiler.h>

// Offscreen preview renderer: draws a model's own GPU buffers with its diffuse textures, two soft
// studio lights and an orbit camera into a small render target shown with ImGui::Image. Runs on
// the render thread inside the overlay frame and leaves the game's pipeline state as it found it.

namespace Krypton::UI::ModelPreview::Detail
{
	namespace
	{
		using Microsoft::WRL::ComPtr;
		using namespace DirectX;

		constexpr char kShader[] = R"(
cbuffer Frame : register(b0)
{
	row_major float4x4 world;
	row_major float4x4 viewProj;
	float4 uvTransform;
	float4 flags;   // x: textured, y: has normals, z: has vertex colours, w: cut-out threshold (<0 none)
	float4 keyLight;
	float4 fillLight;
};
Texture2D    diffuseTex : register(t0);
SamplerState samp       : register(s0);

struct VSIn  { float3 pos : POSITION; float2 uv : TEXCOORD0; float4 nrm : NORMAL; float4 col : COLOR; };
struct PSIn  { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; float3 nrm : NORMAL; float4 col : COLOR; };

PSIn VS(VSIn i)
{
	PSIn o;
	float4 w = mul(float4(i.pos, 1.0), world);
	o.pos = mul(w, viewProj);
	o.uv  = i.uv * uvTransform.xy + uvTransform.zw;
	o.nrm = mul(i.nrm.xyz * 2.0 - 1.0, (float3x3)world);
	o.col = flags.z > 0.5 ? float4(i.col.rgb, 1.0) : float4(1.0, 1.0, 1.0, 1.0);
	return o;
}

float4 PS(PSIn i) : SV_TARGET
{
	float4 tex = flags.x > 0.5 ? diffuseTex.Sample(samp, i.uv) : float4(0.82, 0.82, 0.82, 1.0);
	if (flags.w >= 0.0 && tex.a < flags.w)
		discard;
	float light = 1.0;
	if (flags.y > 0.5) {
		float3 n = normalize(i.nrm);
		float  k = dot(n, keyLight.xyz);
		// Two-sided: faces seen from behind still get a dimmer share of the key light.
		light = 0.36 + 0.72 * saturate(k) + 0.30 * saturate(-k) + 0.22 * saturate(abs(dot(n, fillLight.xyz))) + 0.10 * saturate(n.z);
	}
	return float4(tex.rgb * i.col.rgb * light, 1.0);
}
)";

		struct alignas(16) Constants
		{
			XMFLOAT4X4 world;
			XMFLOAT4X4 viewProj;
			float      uvTransform[4];
			float      flags[4];
			float      keyLight[4];
			float      fillLight[4];
		};
		static_assert(sizeof(Constants) == 192);

		// Everything the pass touches, put back afterwards.
		struct StateBackup
		{
			ID3D11DeviceContext*      ctx;
			ID3D11RenderTargetView*   rtv{ nullptr };
			ID3D11DepthStencilView*   dsv{ nullptr };
			UINT                      viewportCount{ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE };
			D3D11_VIEWPORT            viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
			ID3D11RasterizerState*    raster{ nullptr };
			ID3D11BlendState*         blend{ nullptr };
			float                     blendFactor[4]{};
			UINT                      sampleMask{ 0 };
			ID3D11DepthStencilState*  depth{ nullptr };
			UINT                      stencilRef{ 0 };
			ID3D11InputLayout*        layout{ nullptr };
			D3D11_PRIMITIVE_TOPOLOGY  topology{};
			ID3D11Buffer*             vb{ nullptr };
			UINT                      vbStride{ 0 }, vbOffset{ 0 };
			ID3D11Buffer*             ib{ nullptr };
			DXGI_FORMAT               ibFormat{};
			UINT                      ibOffset{ 0 };
			ID3D11VertexShader*       vs{ nullptr };
			ID3D11PixelShader*        ps{ nullptr };
			ID3D11GeometryShader*     gs{ nullptr };
			ID3D11HullShader*         hs{ nullptr };
			ID3D11DomainShader*       ds{ nullptr };
			ID3D11Buffer*             vsCB{ nullptr };
			ID3D11Buffer*             psCB{ nullptr };
			ID3D11ShaderResourceView* psSRV{ nullptr };
			ID3D11SamplerState*       psSampler{ nullptr };

			explicit StateBackup(ID3D11DeviceContext* a_ctx) :
				ctx(a_ctx)
			{
				ctx->OMGetRenderTargets(1, &rtv, &dsv);
				ctx->RSGetViewports(&viewportCount, viewports);
				ctx->RSGetState(&raster);
				ctx->OMGetBlendState(&blend, blendFactor, &sampleMask);
				ctx->OMGetDepthStencilState(&depth, &stencilRef);
				ctx->IAGetInputLayout(&layout);
				ctx->IAGetPrimitiveTopology(&topology);
				ctx->IAGetVertexBuffers(0, 1, &vb, &vbStride, &vbOffset);
				ctx->IAGetIndexBuffer(&ib, &ibFormat, &ibOffset);
				ctx->VSGetShader(&vs, nullptr, nullptr);
				ctx->PSGetShader(&ps, nullptr, nullptr);
				ctx->GSGetShader(&gs, nullptr, nullptr);
				ctx->HSGetShader(&hs, nullptr, nullptr);
				ctx->DSGetShader(&ds, nullptr, nullptr);
				ctx->VSGetConstantBuffers(0, 1, &vsCB);
				ctx->PSGetConstantBuffers(0, 1, &psCB);
				ctx->PSGetShaderResources(0, 1, &psSRV);
				ctx->PSGetSamplers(0, 1, &psSampler);
			}

			~StateBackup()
			{
				ctx->OMSetRenderTargets(1, &rtv, dsv);
				ctx->RSSetViewports(viewportCount, viewports);
				ctx->RSSetState(raster);
				ctx->OMSetBlendState(blend, blendFactor, sampleMask);
				ctx->OMSetDepthStencilState(depth, stencilRef);
				ctx->IASetInputLayout(layout);
				ctx->IASetPrimitiveTopology(topology);
				ctx->IASetVertexBuffers(0, 1, &vb, &vbStride, &vbOffset);
				ctx->IASetIndexBuffer(ib, ibFormat, ibOffset);
				ctx->VSSetShader(vs, nullptr, 0);
				ctx->PSSetShader(ps, nullptr, 0);
				ctx->GSSetShader(gs, nullptr, 0);
				ctx->HSSetShader(hs, nullptr, 0);
				ctx->DSSetShader(ds, nullptr, 0);
				ctx->VSSetConstantBuffers(0, 1, &vsCB);
				ctx->PSSetConstantBuffers(0, 1, &psCB);
				ctx->PSSetShaderResources(0, 1, &psSRV);
				ctx->PSSetSamplers(0, 1, &psSampler);
				for (IUnknown* p : std::initializer_list<IUnknown*>{ rtv, dsv, raster, blend, depth, layout, vb, ib, vs, ps, gs, hs, ds, vsCB,
						 psCB, psSRV, psSampler }) {
					if (p) {
						p->Release();
					}
				}
			}
		};

		ComPtr<ID3DBlob> Compile(const char* a_entry, const char* a_target)
		{
			ComPtr<ID3DBlob> code, errors;
			if (FAILED(D3DCompile(kShader, sizeof(kShader) - 1, "KryptonModelPreview", nullptr, nullptr, a_entry, a_target,
					D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors))) {
				logger::error("[ModelPreview] Shader {} failed to compile: {}", a_entry,
					errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
				return {};
			}
			return code;
		}
	}

	bool Renderer::Init(ID3D11Device* a_device)
	{
		if (device_ != a_device) {
			*this = Renderer{};
			device_ = a_device;
		}
		if (ready_ || failed_) {
			return ready_;
		}
		failed_ = true;  // until everything below succeeded
		auto vsCode = Compile("VS", "vs_5_0");
		auto psCode = Compile("PS", "ps_5_0");
		if (!vsCode || !psCode ||
			FAILED(a_device->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &vs_)) ||
			FAILED(a_device->CreatePixelShader(psCode->GetBufferPointer(), psCode->GetBufferSize(), nullptr, &ps_))) {
			return false;
		}
		vsCode_ = vsCode;

		D3D11_BUFFER_DESC cb{};
		cb.ByteWidth = sizeof(Constants);
		cb.Usage = D3D11_USAGE_DYNAMIC;
		cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

		D3D11_SAMPLER_DESC sd{};
		sd.Filter = D3D11_FILTER_ANISOTROPIC;
		sd.MaxAnisotropy = 4;
		sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		sd.MaxLOD = D3D11_FLOAT32_MAX;

		D3D11_RASTERIZER_DESC rd{};
		rd.FillMode = D3D11_FILL_SOLID;
		rd.CullMode = D3D11_CULL_NONE;  // winding varies between meshes; a preview shows both sides
		rd.DepthClipEnable = TRUE;

		D3D11_DEPTH_STENCIL_DESC dd{};
		dd.DepthEnable = TRUE;
		dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
		dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;

		D3D11_BLEND_DESC bd{};
		bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

		const std::uint32_t white = 0xFFFFFFFF;
		D3D11_TEXTURE2D_DESC td{};
		td.Width = td.Height = td.MipLevels = td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_IMMUTABLE;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		D3D11_SUBRESOURCE_DATA init{ &white, 4, 4 };
		ComPtr<ID3D11Texture2D> whiteTex;

		if (FAILED(a_device->CreateBuffer(&cb, nullptr, &cb_)) || FAILED(a_device->CreateSamplerState(&sd, &sampler_)) ||
			FAILED(a_device->CreateRasterizerState(&rd, &raster_)) || FAILED(a_device->CreateDepthStencilState(&dd, &depthState_)) ||
			FAILED(a_device->CreateBlendState(&bd, &blend_)) || FAILED(a_device->CreateTexture2D(&td, &init, &whiteTex)) ||
			FAILED(a_device->CreateShaderResourceView(whiteTex.Get(), nullptr, &white_))) {
			logger::error("[ModelPreview] Could not create the preview pipeline.");
			return false;
		}
		failed_ = false;
		ready_ = true;
		return true;
	}

	ID3D11InputLayout* Renderer::Layout(ID3D11Device* a_device, const Surface& a_s)
	{
		const std::uint32_t key = static_cast<std::uint32_t>(a_s.fullPrecision) | (a_s.hasUV << 1) | (a_s.hasNormal << 2) |
		                          (a_s.hasColor << 3) | ((a_s.uvOffset & 0x3F) << 4) | ((a_s.normalOffset & 0x3F) << 10) |
		                          ((a_s.colorOffset & 0x3F) << 16);
		auto& layout = layouts_[key];
		if (layout) {
			return layout.Get();
		}
		// Missing attributes read whatever sits at offset 0; the shader ignores them (flags).
		const D3D11_INPUT_ELEMENT_DESC elements[]{
			{ "POSITION", 0, a_s.fullPrecision ? DXGI_FORMAT_R32G32B32_FLOAT : DXGI_FORMAT_R16G16B16A16_FLOAT, 0, 0,
				D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, a_s.hasUV ? DXGI_FORMAT_R16G16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM, 0, a_s.uvOffset,
				D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "NORMAL", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, a_s.normalOffset, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, a_s.colorOffset, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		};
		if (FAILED(a_device->CreateInputLayout(elements, 4, vsCode_->GetBufferPointer(), vsCode_->GetBufferSize(), &layout))) {
			layouts_.erase(key);
			return nullptr;
		}
		return layout.Get();
	}

	ID3D11DepthStencilView* Renderer::Depth(ID3D11Device* a_device, std::uint32_t a_size)
	{
		auto& d = depth_[a_size];
		if (!d.second) {
			D3D11_TEXTURE2D_DESC td{};
			td.Width = td.Height = a_size;
			td.MipLevels = td.ArraySize = 1;
			td.Format = DXGI_FORMAT_D32_FLOAT;
			td.SampleDesc.Count = 1;
			td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
			if (FAILED(a_device->CreateTexture2D(&td, nullptr, &d.first)) ||
				FAILED(a_device->CreateDepthStencilView(d.first.Get(), nullptr, &d.second))) {
				depth_.erase(a_size);
				return nullptr;
			}
		}
		return d.second.Get();
	}

	bool Renderer::Draw(ID3D11Device* a_device, ID3D11DeviceContext* a_ctx, const Mesh& a_mesh, ID3D11RenderTargetView* a_target,
		std::uint32_t a_size, const View& a_view)
	{
		if (!Init(a_device) || !a_target) {
			return true;
		}
		auto* dsv = Depth(a_device, a_size);
		if (!dsv) {
			return true;
		}

		// Orbit camera framing the model's bounds.
		const XMVECTOR bmin = XMVectorSet(a_mesh.boundMin.x, a_mesh.boundMin.y, a_mesh.boundMin.z, 0.0f);
		const XMVECTOR bmax = XMVectorSet(a_mesh.boundMax.x, a_mesh.boundMax.y, a_mesh.boundMax.z, 0.0f);
		const XMVECTOR center = (bmin + bmax) * 0.5f;
		const float    radius = std::max(0.5f * XMVectorGetX(XMVector3Length(bmax - bmin)), 1.0f);
		constexpr float kFov = XMConvertToRadians(30.0f);
		const float     dist = radius / std::sin(kFov * 0.5f) / std::clamp(a_view.zoom, 0.25f, 8.0f);
		const float     yaw = XMConvertToRadians(a_view.yawDeg);
		const float     pitch = XMConvertToRadians(std::clamp(a_view.pitchDeg, -85.0f, 85.0f));
		const XMVECTOR  toEye = XMVectorSet(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch), 0.0f);
		const XMVECTOR  eye = center + toEye * dist;
		const XMMATRIX  view = XMMatrixLookAtRH(eye, center, XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f));
		const float     nearZ = std::max(dist - radius * 1.5f, dist * 0.01f);
		const XMMATRIX  proj = XMMatrixPerspectiveFovRH(kFov, 1.0f, nearZ, dist + radius * 1.5f);
		const XMVECTOR  side = XMVector3Normalize(XMVector3Cross(XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), toEye));
		const XMVECTOR  key = XMVector3Normalize(toEye * 0.7f + XMVectorSet(0.0f, 0.0f, 0.9f, 0.0f) + side * 0.45f);
		const XMVECTOR  fill = XMVector3Normalize(toEye * 0.5f - side * 0.8f);

		Constants c{};
		XMStoreFloat4x4(&c.viewProj, view * proj);
		XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(c.keyLight), key);
		XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(c.fillLight), fill);

		StateBackup backup(a_ctx);
		const float clear[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
		a_ctx->ClearRenderTargetView(a_target, clear);
		a_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
		a_ctx->OMSetRenderTargets(1, &a_target, dsv);
		const D3D11_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(a_size), static_cast<float>(a_size), 0.0f, 1.0f };
		a_ctx->RSSetViewports(1, &vp);
		a_ctx->RSSetState(raster_.Get());
		const float blendFactor[4]{};
		a_ctx->OMSetBlendState(blend_.Get(), blendFactor, 0xFFFFFFFF);
		a_ctx->OMSetDepthStencilState(depthState_.Get(), 0);
		a_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		a_ctx->VSSetShader(vs_.Get(), nullptr, 0);
		a_ctx->PSSetShader(ps_.Get(), nullptr, 0);
		a_ctx->GSSetShader(nullptr, nullptr, 0);
		a_ctx->HSSetShader(nullptr, nullptr, 0);
		a_ctx->DSSetShader(nullptr, nullptr, 0);
		auto* cb = cb_.Get();
		a_ctx->VSSetConstantBuffers(0, 1, &cb);
		a_ctx->PSSetConstantBuffers(0, 1, &cb);
		auto* sampler = sampler_.Get();
		a_ctx->PSSetSamplers(0, 1, &sampler);

		bool texturesReady = true;
		for (const auto& s : a_mesh.surfaces) {
			auto* layout = Layout(a_device, s);
			if (!layout) {
				continue;
			}
			ID3D11ShaderResourceView* srv = nullptr;
			if (s.diffuse) {
				if (auto* rt = s.diffuse->rendererTexture; rt && rt->resourceView) {
					srv = reinterpret_cast<ID3D11ShaderResourceView*>(rt->resourceView);
				} else {
					texturesReady = false;
				}
			}
			c.world = s.world;
			std::memcpy(c.uvTransform, s.uvTransform, sizeof(c.uvTransform));
			c.flags[0] = (srv && s.hasUV) ? 1.0f : 0.0f;
			c.flags[1] = s.hasNormal ? 1.0f : 0.0f;
			c.flags[2] = s.hasColor ? 1.0f : 0.0f;
			c.flags[3] = (srv && s.hasUV) ? s.alphaRef : -1.0f;
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (FAILED(a_ctx->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
				continue;
			}
			std::memcpy(mapped.pData, &c, sizeof(c));
			a_ctx->Unmap(cb_.Get(), 0);

			a_ctx->IASetInputLayout(layout);
			const UINT offset = 0;
			a_ctx->IASetVertexBuffers(0, 1, &s.vertices, &s.stride, &offset);
			a_ctx->IASetIndexBuffer(s.indices, DXGI_FORMAT_R16_UINT, 0);
			auto* tex = srv ? srv : white_.Get();
			a_ctx->PSSetShaderResources(0, 1, &tex);
			a_ctx->DrawIndexed(s.indexCount, 0, 0);
		}
		ID3D11ShaderResourceView* none = nullptr;
		a_ctx->PSSetShaderResources(0, 1, &none);
		return texturesReady;
	}
}
