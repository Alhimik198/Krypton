#include "UI/AssetBrowser.h"
#include "Assets/BsaIndex.h"
#include "MO2/LooseIndex.h"
#include "MO2/ModIndex.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "Utils/FastFileWalk.h"
#include "Utils/FormUtils.h"

namespace Krypton::UI::AssetBrowser
{
	namespace
	{
		struct FileEntry
		{
			std::string rel;     // lower-case, relative to Data\meshes, backslashes
			std::string name;    // file name
			std::string source;  // winning mod / archive
			bool        loose{ false };
		};

		struct Folder
		{
			std::string      name;
			std::string      path;  // relative, "" for the root
			std::vector<int> children;
			std::vector<int> files;
			int              total{ 0 };  // files in this folder and below
		};

		struct Index
		{
			std::vector<FileEntry> files;
			std::vector<Folder>    folders;  // [0] = root
			std::size_t            looseCount{ 0 };
			std::size_t            bsaCount{ 0 };
			double                 buildSeconds{ 0.0 };
		};

		// One browsable catalog per asset kind (Data\meshes *.nif, Data\textures *.dds).
		struct Catalog
		{
			const char*                  root;
			const char*                  ext;
			std::mutex                   mutex;
			std::shared_ptr<const Index> index;
			std::atomic<bool>            building{ false };
			std::atomic<std::size_t>     progress{ 0 };
			std::atomic<std::uint32_t>   generation{ 0 };  // Invalidate: a build still running is out of date
			std::atomic<bool>            rescan{ false };  // asked for by the player: read the folders themselves
		};

		Catalog& CatalogOf(Kind a_kind)
		{
			static Catalog s_meshes{ "meshes", ".nif" };
			static Catalog s_textures{ "textures", ".dds" };
			return a_kind == Kind::Textures ? s_textures : s_meshes;
		}

		using FileMap = std::unordered_map<std::string, FileEntry>;

		// a_keepLoose: a loose file that is known already stays as it is.
		std::size_t AddLoose(Catalog& a_cat, FileMap& a_map, const std::filesystem::path& a_root, const std::string& a_source, bool a_keepLoose = false)
		{
			std::size_t added = 0;
			Utils::WalkFilesWin32(a_root / a_cat.root, "", [&](const std::string& a_rel, std::uint32_t) {
				if (!a_rel.ends_with(a_cat.ext)) {
					return;
				}
				auto& e = a_map[a_rel];
				if (a_keepLoose && e.loose) {
					return;
				}
				++added;
				e.rel = a_rel;
				e.source = a_source;
				e.loose = true;
				a_cat.progress.fetch_add(1, std::memory_order_relaxed);
			});
			return added;
		}

		std::shared_ptr<const Index> Assemble(const Catalog& a_cat, FileMap a_map, std::chrono::steady_clock::time_point a_t0);

		// a_publish may be called twice: with what is known at once, then with the loose files of the game folder.
		void BuildIndex(Catalog& a_cat, std::vector<MO2::ModEntry> a_mods, std::filesystem::path a_overwrite, std::filesystem::path a_game, bool a_rescan,
			const std::function<void(std::shared_ptr<const Index>)>& a_publish)
		{
			const auto t0 = std::chrono::steady_clock::now();
			FileMap    map;
			map.reserve(120000);

			const bool meshes = std::string_view(a_cat.root) == "meshes";
			for (auto& [rel, src] : meshes ? Assets::BsaIndex::GetSingleton()->ListAllPaths() :
			                                 Assets::BsaIndex::GetSingleton()->ListArchiveFiles(a_cat.root, a_cat.ext)) {
				auto& e = map[rel];
				e.rel = rel;
				e.source = std::move(src);
				e.loose = false;
			}

			std::error_code ec;
			const auto      data = a_game.empty() ? a_game : std::filesystem::is_directory(a_game / "Data", ec) ? a_game / "Data" : a_game;

			// The files of the mods were read at the game start already. The game folder was not, and under MO2 it
			// shows every mod's files once more, which takes seconds: the list is usable before that.
			if (const auto* loose = MO2::LooseIndex::GetSingleton(); !a_rescan && !a_mods.empty() && loose->IsReady()) {
				for (auto& [rel, mod] : loose->List(a_cat.root, a_cat.ext)) {
					auto& e = map[rel];
					e.rel = rel;
					e.source = mod == "<Overwrite>" ? "Overwrite" : std::move(mod);
					e.loose = true;
				}
				a_cat.progress.store(map.size());
				a_publish(Assemble(a_cat, map, t0));
				if (!data.empty() && AddLoose(a_cat, map, data, "Data", true) > 0) {
					a_publish(Assemble(a_cat, std::move(map), t0));
				}
				return;
			}

			if (!data.empty()) {
				AddLoose(a_cat, map, data, "Data");
			}
			std::ranges::sort(a_mods, {}, &MO2::ModEntry::priority);
			for (const auto& m : a_mods) {
				if (m.enabled) {
					AddLoose(a_cat, map, m.path, m.name);
				}
			}
			if (!a_overwrite.empty()) {
				AddLoose(a_cat, map, a_overwrite, "Overwrite");
			}
			if (a_mods.empty() && a_overwrite.empty()) {
				AddLoose(a_cat, map, std::filesystem::path("Data"), "Data");  // no MO2 layout: walk the (virtual) Data folder
			}
			a_publish(Assemble(a_cat, std::move(map), t0));
		}

		std::shared_ptr<const Index> Assemble(const Catalog& a_cat, FileMap a_map, std::chrono::steady_clock::time_point a_t0)
		{
			auto idx = std::make_shared<Index>();
			idx->files.reserve(a_map.size());
			for (auto& [_, e] : a_map) {
				const auto slash = e.rel.find_last_of('\\');
				e.name = slash == std::string::npos ? e.rel : e.rel.substr(slash + 1);
				(e.loose ? idx->looseCount : idx->bsaCount)++;
				idx->files.push_back(std::move(e));
			}
			std::ranges::sort(idx->files, {}, &FileEntry::rel);

			idx->folders.push_back(Folder{ a_cat.root, "", {}, {}, 0 });
			std::unordered_map<std::string, int> byPath;
			byPath[""] = 0;
			for (int fi = 0; fi < static_cast<int>(idx->files.size()); ++fi) {
				const auto& rel = idx->files[fi].rel;
				int         parent = 0;
				std::size_t start = 0;
				while (true) {
					const auto slash = rel.find('\\', start);
					if (slash == std::string::npos) {
						break;
					}
					const std::string path = rel.substr(0, slash);
					auto              it = byPath.find(path);
					if (it == byPath.end()) {
						Folder f;
						f.name = rel.substr(start, slash - start);
						f.path = path;
						idx->folders.push_back(std::move(f));
						const int id = static_cast<int>(idx->folders.size()) - 1;
						idx->folders[parent].children.push_back(id);
						it = byPath.emplace(path, id).first;
					}
					idx->folders[parent].total++;
					parent = it->second;
					start = slash + 1;
				}
				idx->folders[parent].total++;
				idx->folders[parent].files.push_back(fi);
			}
			for (auto& f : idx->folders) {
				std::ranges::sort(f.children, [&](int a, int b) { return idx->folders[a].name < idx->folders[b].name; });
			}
			idx->buildSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - a_t0).count();
			logger::info("[AssetBrowser] Indexed {} {} files ({} loose, {} in BSAs) in {:.1f} s.",
				idx->files.size(), a_cat.ext, idx->looseCount, idx->bsaCount, idx->buildSeconds);
			return idx;
		}

		std::shared_ptr<const Index> Current(Catalog& a_cat)
		{
			std::scoped_lock lk(a_cat.mutex);
			return a_cat.index;
		}

		void StartBuild(Catalog& a_cat)
		{
			if (a_cat.building.exchange(true)) {
				return;
			}
			a_cat.progress.store(0);
			const auto* mo2 = MO2::ModIndex::GetSingleton();
			std::vector<MO2::ModEntry> mods = mo2->GetMods();  // copied here: the worker never touches ModIndex
			std::thread([&a_cat, mods = std::move(mods), ow = mo2->GetOverwriteDir(), game = mo2->GetGameDir(),
							rescan = a_cat.rescan.load(), gen = a_cat.generation.load()]() mutable {
				const auto publish = [&](std::shared_ptr<const Index> a_idx) {
					std::scoped_lock lk(a_cat.mutex);
					if (a_cat.generation.load() == gen) {
						a_cat.index = std::move(a_idx);
					}
				};
				try {
					BuildIndex(a_cat, std::move(mods), std::move(ow), std::move(game), rescan, publish);
				} catch (const std::exception& e) {
					logger::error("[AssetBrowser] Index build failed: {}", e.what());
					if (!Current(a_cat)) {
						auto empty = std::make_shared<Index>();
						empty->folders.push_back(Folder{ a_cat.root, "", {}, {}, 0 });
						publish(std::move(empty));
					}
				}
				a_cat.building.store(false);
			}).detach();
		}

		struct BrowserState
		{
			int              folder{ -1 };
			std::string      folderPath;  // the same folder in a newer index
			const Index*     folderFor{ nullptr };
			char             search[128]{};
			std::string      lastQuery;
			std::vector<int> results;
			const Index*     resultsFor{ nullptr };
		};

		BrowserState& StateFor(const char* a_id)
		{
			static std::unordered_map<std::string, BrowserState> s_states;
			return s_states[a_id];
		}

		void DrawFolderNode(const Index& a_idx, int a_id, BrowserState& a_st)
		{
			const auto& f = a_idx.folders[a_id];
			ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
			                           ImGuiTreeNodeFlags_SpanAvailWidth;
			if (f.children.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
			if (a_st.folder == a_id) flags |= ImGuiTreeNodeFlags_Selected;
			if (a_id == 0) flags |= ImGuiTreeNodeFlags_DefaultOpen;
			const bool open = ImGui::TreeNodeEx(a_id == 0 ? "<root>" : f.path.c_str(), flags,  // by path: the numbers change with the index
				
				"%s  (%d)", f.name.c_str(), f.total);
			if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
				a_st.folder = a_id;
				a_st.folderPath = f.path;
				a_st.search[0] = '\0';
			}
			if (open) {
				for (const int c : f.children) {
					DrawFolderNode(a_idx, c, a_st);
				}
				ImGui::TreePop();
			}
		}
	}

	void Invalidate()
	{
		for (const auto k : { Kind::Meshes, Kind::Textures }) {
			auto&            cat = CatalogOf(k);
			std::scoped_lock lk(cat.mutex);
			cat.generation.fetch_add(1);
			cat.rescan.store(true);
			cat.index.reset();
		}
	}

	void DrawMeshBrowser(const char* a_id, float a_height, const Callbacks& a_cb)
	{
		DrawBrowser(Kind::Meshes, a_id, a_height, a_cb);
	}

	const char* TextureSlotHint(std::string_view a_rel)
	{
		auto stem = a_rel;
		if (const auto dot = stem.rfind('.'); dot != std::string_view::npos) stem = stem.substr(0, dot);
		const auto ends = [&](std::string_view a_suf) { return stem.size() > a_suf.size() && stem.ends_with(a_suf); };
		if (ends("_n") || ends("_msn")) return TrN("Normal");
		if (ends("_g") || ends("_glow") || ends("_sk")) return TrN("Glow");
		if (ends("_p") || ends("_h")) return TrN("Height");
		if (ends("_e") || ends("_env")) return TrN("Reflection");
		if (ends("_m") || ends("_em")) return TrN("Reflection mask");
		if (ends("_s") || ends("_spec")) return TrN("Shine");
		if (ends("_b") || ends("_bl")) return TrN("Backlight");
		return TrN("Color");
	}

	void DrawBrowser(Kind a_kind, const char* a_id, float a_height, const Callbacks& a_cb)
	{
		auto&             cat = CatalogOf(a_kind);
		const bool        textures = a_kind == Kind::Textures;
		ImGui::PushID(a_id);
		auto& st = StateFor(a_id);
		const auto idx = Current(cat);
		if (!idx) {
			StartBuild(cat);
			ImGui::Spacing();
			ImGui::TextColored(Theme::kAccent, "%s", TrF("Indexing the Data\\{} folder of your load order...", cat.root).c_str());
			ImGui::TextColored(Theme::kMuted, "%s", TrF("{} files found so far. This runs in the background, the game keeps going.",
				cat.progress.load()).c_str());
			ImGui::Dummy(ImVec2(0.0f, std::max(0.0f, a_height - 60.0f)));
			ImGui::PopID();
			return;
		}

		if (std::exchange(st.folderFor, idx.get()) != idx.get() && st.folder >= 0) {
			const auto it = std::ranges::find(idx->folders, st.folderPath, &Folder::path);
			st.folder = it != idx->folders.end() ? static_cast<int>(it - idx->folders.begin()) : -1;
		}
		if (st.folder < 0 || st.folder >= static_cast<int>(idx->folders.size())) {
			st.folder = 0;
			for (const int c : idx->folders[0].children) {
				if (idx->folders[c].name == (textures ? "architecture" : "effects")) {
					st.folder = c;
				}
			}
			st.folderPath = idx->folders[st.folder].path;
		}

		// Toolbar
		Widgets::SearchBox("##abSearch", st.search, sizeof(st.search),
			textures ? Tr("Search all textures: words in any order, -word excludes (e.g. stone wall -_n)") :
			           Tr("Search all meshes: words in any order, -word excludes (e.g. fire torch -small)"),
			ImGui::GetContentRegionAvail().x - 90.0f);
		ImGui::SameLine();
		if (ImGui::SmallButton(Tr("Rescan##ab"))) {
			Invalidate();
		}
		Widgets::Tooltip(Tr("Read the folders again (after installing or enabling mods)."));

		const std::string q = FormUtils::Trim(st.search);
		if (q != st.lastQuery || st.resultsFor != idx.get()) {
			st.lastQuery = q;
			st.resultsFor = idx.get();
			st.results.clear();
			if (!q.empty()) {
				const auto query = Widgets::ParseQuery(q);
				std::vector<std::pair<int, int>> scored;
				for (int i = 0; i < static_cast<int>(idx->files.size()); ++i) {
					const auto& e = idx->files[i];
					int         s = Widgets::MatchScore(e.rel, query);
					if (s < 0) continue;
					if (Widgets::MatchScore(e.name, query) >= 0) s += 15;  // name hits beat folder hits
					scored.emplace_back(-s, i);
				}
				std::ranges::sort(scored);
				for (std::size_t i = 0; i < scored.size() && i < 3000; ++i) {
					st.results.push_back(scored[i].second);
				}
			}
		}

		const float treeW = std::max(150.0f, ImGui::GetContentRegionAvail().x * 0.34f);
		const float bodyH = std::max(120.0f, a_height - ImGui::GetFrameHeightWithSpacing());

		ImGui::BeginChild("##abTree", ImVec2(treeW, bodyH), ImGuiChildFlags_Borders);
		DrawFolderNode(*idx, 0, st);
		ImGui::EndChild();
		ImGui::SameLine();

		ImGui::BeginChild("##abFiles", ImVec2(0.0f, bodyH), ImGuiChildFlags_Borders);
		const bool         searching = !q.empty();
		const auto&        folder = idx->folders[st.folder];
		const std::vector<int>& list = searching ? st.results : folder.files;
		if (searching) {
			ImGui::TextColored(Theme::kMuted, "%s", TrF("{} matches{}", st.results.size(), st.results.size() >= 3000 ? "+" : "").c_str());
		} else {
			ImGui::TextColored(Theme::kMuted, "%s\\%s", cat.root, folder.path.c_str());
			if (folder.files.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", TrF("No {} files directly here: open a sub-folder on the left, or search.", cat.ext).c_str());
			}
		}

		constexpr auto tflags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
		if (!list.empty() && ImGui::BeginTable("##abTbl", 3, tflags)) {
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn(Tr("File"), ImGuiTableColumnFlags_WidthStretch, 1.3f);
			ImGui::TableSetupColumn(textures ? Tr("Kind") : Tr("From"), ImGuiTableColumnFlags_WidthStretch, 0.7f);
			ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, textures ? 1.0f : 96.0f);
			ImGui::TableHeadersRow();
			ImGuiListClipper clip;
			clip.Begin(static_cast<int>(list.size()));
			while (clip.Step()) {
				for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row) {
					const auto& e = idx->files[list[row]];
					const bool  previewing = a_cb.isPreviewing && a_cb.isPreviewing(e.rel);
					ImGui::PushID(list[row]);
					ImGui::TableNextRow();
					if (previewing) {
						ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
					}
					ImGui::TableNextColumn();
					const std::string label = searching ? e.rel : e.name;
					if (ImGui::Selectable(label.c_str(), previewing, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
						if (a_cb.preview) a_cb.preview(e.rel);
					}
					if (textures) {
						Widgets::TexturePreviewTooltip("textures\\" + e.rel,
							std::format("{}\ntextures\\{}\n{}: {}{}", Tr("Click to use this texture"), e.rel, Tr("From"), e.source, e.loose ? "" : " (BSA)"),
							std::string_view(TextureSlotHint(e.rel)) == "Reflection");
					} else if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
						ImGui::SetTooltip("%s\n%s\\%s\n%s: %s%s", Tr("Click to preview on the object"),
							cat.root, e.rel.c_str(), Tr("From"), e.source.c_str(), e.loose ? "" : " (BSA)");
					}
					ImGui::TableNextColumn();
					if (textures) {
						ImGui::TextColored(Theme::kMuted, "%s", Tr(TextureSlotHint(e.rel)));
					} else {
						ImGui::TextColored(e.loose ? Theme::kTabTextIdle : Theme::kBsaTint, "%s", e.source.c_str());
					}
					ImGui::TableNextColumn();
					if (a_cb.attach && ImGui::SmallButton(Tr("Attach"))) {
						a_cb.attach(e.rel, e.name);
					}
					Widgets::Tooltip(Tr("Add this effect to the object (as an unsaved preview)."));
					if (a_cb.toggleLibrary) {
						ImGui::SameLine(0.0f, 3.0f);
						const bool inLib = a_cb.inLibrary && a_cb.inLibrary(e.rel);
						if (Widgets::Chip(inLib ? "*##lib" : "+##lib", inLib,
								inLib ? Tr("In your library (click to remove)") : Tr("Add to your library for quick access"))) {
							a_cb.toggleLibrary(e.rel, e.name, e.source);
						}
					}
					ImGui::PopID();
				}
			}
			ImGui::EndTable();
		}
		ImGui::EndChild();
		ImGui::PopID();
	}
}
