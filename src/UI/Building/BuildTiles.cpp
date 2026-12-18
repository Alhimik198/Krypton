#include "BuildTiles.h"
#include "Building/BuildMode.h"
#include "UI/Localization.h"
#include "UI/ModelPreview.h"
#include "UI/Theme.h"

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
		const auto label = EntryLabel(a_e);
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
			if (auto* file = form->GetFile(0); file) {
				e.plugin = file->GetFilename();
			}
			if (auto* model = form->As<RE::TESModel>(); model && model->GetModel()) {
				e.model = model->GetModel();
			}
		}
		return e;
	}

	void DrawTileGrid(const char* a_id, std::size_t a_count, float a_height, const std::function<void(std::size_t, float)>& a_tile)
	{
		if (!ImGui::BeginChild(a_id, ImVec2(0.0f, a_height), ImGuiChildFlags_Borders)) {
			ImGui::EndChild();
			return;
		}
		const float side = std::round(ImGui::GetFontSize() * 6.5f);
		const float gap = 6.0f;
		const int   cols = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap) / (side + gap)));
		const int   count = static_cast<int>(a_count);
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
		ImGuiListClipper clip;
		clip.Begin((count + cols - 1) / cols, side + ImGui::GetTextLineHeight() + 6.0f + gap);
		while (clip.Step()) {
			for (int line = clip.DisplayStart; line < clip.DisplayEnd; ++line) {
				for (int col = 0; col < cols && line * cols + col < count; ++col) {
					if (col > 0) {
						ImGui::SameLine();
					}
					a_tile(static_cast<std::size_t>(line * cols + col), side);
				}
			}
		}
		ImGui::PopStyleVar();
		ImGui::EndChild();
	}
}
