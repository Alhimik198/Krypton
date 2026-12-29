#include "BuildTiles.h"
#include "Building/BuildMode.h"
#include "UI/Localization.h"
#include "UI/ModelPreview.h"
#include "UI/Theme.h"
#include "Utils/FormUtils.h"

// Catalog pieces shared by the Build section's catalog and favourites.

namespace Krypton::UI::BuildTiles
{
	std::string EntryLabel(const B::CatalogEntry& a_e)
	{
		return a_e.editorID.empty() ? (a_e.name.empty() ? std::format("{:08X}", a_e.formID) : a_e.name) : a_e.editorID;
	}

	void EntryTooltip(const B::CatalogEntry& a_e, bool a_picture)
	{
		ImGui::BeginTooltip();
		if (a_picture) {
			if (const auto tex = ModelPreview::Thumbnail(a_e.formID); tex) {
				ImGui::Image(tex, ImVec2(160.0f, 160.0f));
			}
		}
		ImGui::TextColored(Theme::kAccent, "%s", EntryLabel(a_e).c_str());
		if (!a_e.name.empty()) {
			ImGui::TextUnformatted(a_e.name.c_str());
		}
		ImGui::TextColored(Theme::kMuted, "%s", std::format("{}  {:08X}  {}", Tr(B::BuildCatalog::TypeLabel(a_e.type)), a_e.formID, a_e.plugin).c_str());
		ImGui::TextColored(Theme::kMuted, "%s", a_e.model.c_str());
		ImGui::EndTooltip();
	}

	// Cut in the middle: names of one family differ at the end (CommonChair01, CommonChair01Alt).
	static std::string FitName(const std::string& a_name, float a_width)
	{
		if (ImGui::CalcTextSize(a_name.c_str()).x <= a_width) {
			return a_name;
		}
		const auto inside = [&](std::size_t a_i) { return a_i < a_name.size() && (static_cast<unsigned char>(a_name[a_i]) & 0xC0) == 0x80; };
		for (std::size_t keep = a_name.size() - 1; keep > 2; --keep) {
			std::size_t head = keep / 2;
			std::size_t tail = a_name.size() - (keep - head);
			while (head > 0 && inside(head)) --head;  // whole UTF-8 characters
			while (inside(tail)) ++tail;
			auto text = a_name.substr(0, head) + ".." + a_name.substr(tail);
			if (ImGui::CalcTextSize(text.c_str()).x <= a_width) {
				return text;
			}
		}
		return a_name;
	}

	// One catalog tile: the model's picture with the object's name under it.
	void DrawTile(const B::CatalogEntry& a_e, float a_side, bool a_current, bool a_favorite, const std::function<void()>& a_onItem)
	{
		const float  lineH = ImGui::GetTextLineHeight();
		const ImVec2 size{ a_side, a_side + lineH + 6.0f };
		const ImVec2 p0 = ImGui::GetCursorScreenPos();
		const ImVec2 p1{ p0.x + size.x, p0.y + size.y };
		ImGui::PushID(static_cast<int>(a_e.formID));
		if (ImGui::InvisibleButton("##tile", size)) {
			B::BuildMode::GetSingleton()->SelectBase(a_e.formID);
		}
		if (a_onItem) {
			a_onItem();
		}
		if (ImGui::BeginPopupContextItem("##tileMenu")) {
			FavoriteMenu(a_e.formID);
			TileExtraMenu(a_e);
			ImGui::EndPopup();
		}
		const bool hovered = ImGui::IsItemHovered();
		auto*      dl = ImGui::GetWindowDrawList();
		dl->AddRectFilled(p0, p1, ImGui::GetColorU32(hovered ? Theme::kFrameHover : Theme::kFrameBg), 4.0f);
		const ImVec2 i0{ p0.x + 3.0f, p0.y + 3.0f };
		const ImVec2 i1{ p1.x - 3.0f, p0.y + a_side - 3.0f };
		if (const auto tex = ModelPreview::Thumbnail(a_e.formID); tex) {
			dl->AddImage(tex, i0, i1);
		} else {
			const auto  info = ModelPreview::GetInfo(a_e.formID);
			const char* text = info.failed ? Tr("No preview") : "...";
			const auto  ts = ImGui::CalcTextSize(text);
			dl->AddText(ImVec2((i0.x + i1.x - ts.x) * 0.5f, (i0.y + i1.y - ts.y) * 0.5f), ImGui::GetColorU32(Theme::kMuted), text);
		}
		const auto label = FitName(EntryLabel(a_e), a_side - 8.0f);
		dl->PushClipRect(ImVec2(p0.x + 4.0f, p0.y), ImVec2(p1.x - 4.0f, p1.y), true);
		dl->AddText(ImVec2(p0.x + 4.0f, p0.y + a_side), ImGui::GetColorU32(a_current ? Theme::kAccent : ImVec4(0.85f, 0.86f, 0.88f, 1.0f)),
			label.c_str());
		dl->PopClipRect();
		if (a_current) {
			dl->AddRect(p0, p1, ImGui::GetColorU32(Theme::kAccent), 4.0f, 0, 2.0f);
		}
		if (a_favorite) {
			dl->AddText(ImVec2(p1.x - 14.0f, p0.y + 3.0f), ImGui::GetColorU32(Theme::kWarn), "*");
		}
		if (hovered) {
			EntryTooltip(a_e, false);
		}
		ImGui::PopID();
	}


	B::CatalogEntry EntryFor(RE::FormID a_base)
	{
		if (const auto* e = B::BuildCatalog::GetSingleton()->Find(a_base); e) {
			return *e;
		}
		B::CatalogEntry e;
		e.formID = a_base;
		if (auto* form = RE::TESForm::LookupByID(a_base); form) {
			e.type = form->GetFormType();
			e.editorID = B::BuildCatalog::Label(form);
			if (const char* n = form->GetName(); n) {
				e.name = n;
			}
			e.plugin = FormUtils::GetPluginName(form);
			e.model = FormUtils::GetModelPath(form);
		}
		return e;
	}

	namespace
	{
		float g_tileScale{ 1.0f };
	}

	float TileScale() { return g_tileScale; }
	void  SetTileScale(float a_scale) { g_tileScale = std::clamp(a_scale, 0.6f, 2.0f); }
	float TileSide() { return std::round(ImGui::GetFontSize() * 6.0f * g_tileScale); }

	void HandleTileZoom()
	{
		const auto& io = ImGui::GetIO();
		if (io.KeyCtrl && io.MouseWheel != 0.0f && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
			SetTileScale(g_tileScale + (io.MouseWheel > 0.0f ? 0.1f : -0.1f));
			ImGui::SetScrollY(ImGui::GetScrollY());  // the wheel zooms instead of scrolling
		}
	}
}
