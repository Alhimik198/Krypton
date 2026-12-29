#include "Building/BuildCatalog.h"
#include "Building/BuildMode.h"
#include "Building/Favorites.h"
#include "Building/PlacementStore.h"
#include "BuildTiles.h"
#include "UI/BuildUI.h"
#include "UI/Localization.h"
#include "UI/ModelPreview.h"
#include "UI/OverlayRenderer.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"

// Quick pick in build mode: Space opens a small search box at the mouse; type, arrows, Enter takes
// the object into the hand. With nothing typed it offers the recent objects and favourites.

namespace Krypton::UI::BuildQuick
{
	namespace
	{
		namespace B = Krypton::Building;

		constexpr int kMaxRows = 12;

		struct State
		{
			bool                                 open{ false };
			bool                                 focus{ false };
			ImVec2                               at{};
			char                                 query[96]{};
			int                                  cursor{ 0 };
			std::string                          lastQuery{ "\x01" };
			std::vector<const B::CatalogEntry*>  rows;
		};

		State& S()
		{
			static State s;
			return s;
		}

		void Refresh(State& a_s)
		{
			if (a_s.lastQuery == a_s.query) {
				return;
			}
			a_s.lastQuery = a_s.query;
			a_s.rows.clear();
			a_s.cursor = 0;
			auto*      cat = B::BuildCatalog::GetSingleton();
			const auto needle = FormUtils::ToLower(FormUtils::Trim(a_s.query));
			if (needle.empty()) {
				std::unordered_set<RE::FormID> seen;
				const auto add = [&](RE::FormID a_id) {
					if (const auto* e = cat->Find(a_id); e && seen.insert(a_id).second && a_s.rows.size() < kMaxRows) {
						a_s.rows.push_back(e);
					}
				};
				for (const auto id : B::PlacementStore::GetSingleton()->Recent()) {
					add(id);
				}
				for (const auto& g : B::Favorites::GetSingleton()->Groups()) {
					for (const auto id : g.items) {
						add(id);
					}
				}
				return;
			}
			// Every word must match; names starting with the first word come first.
			std::vector<std::string> words;
			for (std::size_t i = 0; i < needle.size();) {
				const auto j = needle.find(' ', i);
				if (j != i) {
					words.push_back(needle.substr(i, j == std::string::npos ? std::string::npos : j - i));
				}
				if (j == std::string::npos) {
					break;
				}
				i = j + 1;
			}
			std::vector<const B::CatalogEntry*> starts, contains;
			for (const auto& e : cat->Entries()) {
				if (e.type == RE::FormType::Sound) {
					continue;  // no model; the catalog lists them under their type
				}
				if (!std::ranges::all_of(words, [&](const std::string& w) { return e.haystack.find(w) != std::string::npos; })) {
					continue;
				}
				(e.haystack.starts_with(words.front()) ? starts : contains).push_back(&e);
				if (starts.size() >= kMaxRows) {
					break;
				}
			}
			for (auto* e : starts) {
				if (a_s.rows.size() < kMaxRows) a_s.rows.push_back(e);
			}
			for (auto* e : contains) {
				if (a_s.rows.size() < kMaxRows) a_s.rows.push_back(e);
			}
		}

		void Close(State& a_s)
		{
			a_s.open = false;
			a_s.query[0] = '\0';
			a_s.lastQuery = "\x01";
		}
	}

	bool IsOpen()
	{
		return S().open;
	}

	void Draw()
	{
		auto&       s = S();
		auto*       bm = B::BuildMode::GetSingleton();
		const auto& io = ImGui::GetIO();
		if (!bm->IsActive()) {
			if (s.open) {
				Close(s);
			}
			return;
		}
		if (!s.open) {
			if (!OverlayRenderer::GetSingleton()->IsFreeLook() && !io.WantTextInput && !Widgets::IsDialogOpen() && !BuildSave::IsOpen() && ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
				B::BuildCatalog::GetSingleton()->RequestBuild();
				s.open = true;
				s.focus = true;
				s.at = io.MousePos;
			}
			return;
		}
		const float w = 360.0f;
		const ImVec2 pos{ std::clamp(s.at.x - w * 0.5f, 8.0f, std::max(8.0f, io.DisplaySize.x - w - 8.0f)),
			std::clamp(s.at.y + 16.0f, 8.0f, std::max(8.0f, io.DisplaySize.y - 460.0f)) };
		ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(w, 0.0f), ImGuiCond_Always);
		constexpr auto kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
		                        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse;
		if (!ImGui::Begin("##buildQuickPick", nullptr, kFlags)) {
			ImGui::End();
			return;
		}
		auto* cat = B::BuildCatalog::GetSingleton();
		if (s.focus) {
			ImGui::SetKeyboardFocusHere();
			s.focus = false;
		}
		ImGui::SetNextItemWidth(-1.0f);
		const bool enter = ImGui::InputTextWithHint("##qp", Tr("Find an object (Enter takes it, Esc closes)"), s.query, sizeof(s.query),
			ImGuiInputTextFlags_EnterReturnsTrue);
		const bool typing = ImGui::IsItemActive();
		bool       close = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
		if (!cat->IsReady()) {
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Collecting placeable objects..."));
		} else {
			Refresh(s);
			const int count = static_cast<int>(s.rows.size());
			if (typing && count > 0) {
				if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) s.cursor = (s.cursor + 1) % count;
				if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) s.cursor = (s.cursor + count - 1) % count;
			}
			if (count == 0) {
				ImGui::TextColored(Theme::kMuted, "%s", s.query[0] ? Tr("Nothing matches.") : Tr("Type a name, EditorID or model."));
			} else if (!s.query[0]) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Recent and favorites:"));
			}
			const float side = ImGui::GetTextLineHeight() * 2.0f;
			for (int i = 0; i < count; ++i) {
				const auto& e = *s.rows[i];
				ImGui::PushID(i);
				const ImVec2 p0 = ImGui::GetCursorScreenPos();
				if (ImGui::Selectable("##row", i == s.cursor, 0, ImVec2(0.0f, side))) {
					bm->SelectBase(e.formID);
					close = true;
				}
				if (ImGui::IsItemHovered()) {
					s.cursor = i;
				}
				auto* dl = ImGui::GetWindowDrawList();
				if (const auto tex = ModelPreview::Thumbnail(e.formID); tex) {
					dl->AddImage(tex, p0, ImVec2(p0.x + side, p0.y + side));
				}
				const float tx = p0.x + side + 6.0f;
				dl->AddText(ImVec2(tx, p0.y), ImGui::GetColorU32(Theme::kAccent), BuildTiles::EntryLabel(e).c_str());
				dl->AddText(ImVec2(tx, p0.y + ImGui::GetTextLineHeight()), ImGui::GetColorU32(Theme::kMuted),
					std::format("{}  {}", Tr(B::BuildCatalog::TypeLabel(e.type)), e.plugin).c_str());
				ImGui::PopID();
			}
			if (enter && count > 0) {
				bm->SelectBase(s.rows[std::clamp(s.cursor, 0, count - 1)]->formID);
				close = true;
			}
		}
		// A click outside closes it (and still places, as usual).
		if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
			close = true;
		}
		ImGui::End();
		if (close) {
			Close(s);
		}
	}
}
