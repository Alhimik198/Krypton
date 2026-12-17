#pragma once

// 3D pictures of base objects' models for lists and pickers: small thumbnails and an interactive
// viewer. The models are drawn by Krypton itself (textures + studio light) into offscreen images,
// so nothing is added to the world. Everything here runs on the render thread (ImGui code).

namespace Krypton::UI::ModelPreview
{
	struct Info
	{
		bool          ready{ false };   // the model was looked at (size / triangles are known)
		bool          failed{ false };  // nothing can be shown; see error
		std::string   error;            // English, pass through Tr()
		RE::NiPoint3  size{};           // width / depth / height in game units
		std::uint32_t triangles{ 0 };
	};

	// Thumbnail of the model; 0 while it is being made (asking for it starts that).
	ImTextureID Thumbnail(RE::FormID a_base);

	// Square viewer of a_side pixels: drag turns, wheel zooms, double-click resets. One per frame.
	void Viewer(RE::FormID a_base, float a_side);

	Info GetInfo(RE::FormID a_base);

	// Thumbnails are kept on disk between game starts; this deletes them (and the ones in memory, so
	// they are drawn again). Returns how many files were removed.
	std::size_t ClearSavedThumbnails();

	// Overlay renderer, after ImGui::Render() and before the draw data is drawn: makes the
	// pictures asked for this frame.
	void RenderPending(ID3D11Device* a_device, ID3D11DeviceContext* a_ctx);
}
