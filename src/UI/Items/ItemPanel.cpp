#include "Building/BuildCatalog.h"
#include "Core/MainTask.h"
#include "Items/ItemForge.h"
#include "UI/ItemPanel.h"
#include "UI/Localization.h"
#include "UI/PanelRegistry.h"
#include "UI/Settings.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"

// "Item" section: stats of a weapon, armor or other item (the selected object, something in the
// player's inventory or any item found by search), clones made from it, where it shows up
// (leveled lists, merchants, containers, NPCs) and its forge / temper recipes.

namespace Krypton::UI::ItemPanel
{
	namespace
	{
		namespace I = Krypton::Items;

		struct Row  // something to pick: an item, or a place to put one
		{
			RE::FormID    id{ 0 };
			std::string   label;
			std::string   hay;  // lower case
			std::int32_t  count{ 0 };
			I::TargetKind kind{ I::TargetKind::Container };
			bool          merchant{ false };
			RE::FormType  type{ RE::FormType::None };
			int           plugin{ -1 };  // into Index::plugins
			std::string   note;          // plugin name, shown on the right
		};

		// Every item of the load order, by the plugin that brings it. Built once on the main thread,
		// then only read.
		struct Index
		{
			struct Plugin
			{
				std::string name;
				std::string lower;
				int         count{ 0 };
			};
			std::vector<Row>    rows;
			std::vector<Plugin> plugins;  // load order
		};

		enum class Source : int { Mods, Inventory, Clones };

		struct State
		{
			RE::FormID current{ 0 };
			int        tab{ 0 };

			std::mutex                     m;  // guards the lists filled on the main thread
			std::vector<Row>               inventory;
			bool                           inventoryBusy{ false };
			std::shared_ptr<const Index>   index;
			bool                           indexBusy{ false };
			std::vector<Row>               targets;
			bool                           targetsBusy{ false };
			bool                           targetsReady{ false };
			std::vector<I::Appearance>     appearances;
			std::vector<I::RecipeView>     recipes;
			RE::FormID                     scannedFor{ 0 };
			std::uint32_t                  listRevision{ 0 };
			std::string                    nameSeen;
			bool                           scanBusy{ false };
			std::uint64_t                  scanGen{ 0 };
			std::map<RE::FormID, std::string> labels;  // target / ingredient names from the scan

			char search[128]{};
			Source       source{ Source::Inventory };
			bool         sourceLoaded{ false };
			int          listFrame{ -2 };  // the frame the list was drawn last
			std::string  plugin;  // filter: lower-case name, empty: all
			RE::FormType type{ RE::FormType::None };
			char         pluginQuery[64]{};
			// The list as filtered last (rebuilt when a filter changes; render thread).
			std::string                  shownKey;
			std::shared_ptr<const Index> shownIndex;
			std::vector<Row>             shown;
			char targetSearch[128]{};
			int  targetFilter{ 0 };  // 0 all, 1 leveled lists, 2 merchants, 3 containers, 4 NPCs
			int  addLevel{ 1 };
			int  addCount{ 1 };
			RE::FormID addTarget{ 0 };

			char nameBuf[256]{};
			RE::FormID nameFor{ 0 };

			char cloneEditorID[128]{};
			char cloneName[256]{};
			bool cloneLists{ true };
			bool cloneRecipes{ true };
			RE::FormID cloneFor{ 0 };
			std::string status;
			std::atomic<RE::FormID> pendingSelect{ 0 };
			std::string             toast;  // set on the main thread, shown by the render thread (under m)
		};

		State g;

		std::string ItemLabel(RE::FormID a_id)
		{
			auto* form = RE::TESForm::LookupByID(a_id);
			if (!form) {
				return std::format("{:08X}", a_id);
			}
			std::string name = form->GetName();
			std::string edid;
			if (const auto c = I::ItemForge::GetSingleton()->GetClone(a_id)) {
				edid = c->editorID;
			} else {
				edid = FormUtils::GetEditorID(form);
			}
			if (name.empty()) {
				return edid.empty() ? std::format("{:08X}", a_id) : edid;
			}
			return edid.empty() ? name : std::format("{} [{}]", name, edid);
		}

		std::string FormLabel(const RE::TESForm* a_form)
		{
			if (!a_form) {
				return "?";
			}
			auto edid = FormUtils::GetEditorID(a_form);
			std::string name = a_form->GetName();
			if (!edid.empty()) {
				return name.empty() ? edid : std::format("{} ({})", edid, name);
			}
			if (!name.empty()) {
				return std::format("{} {:08X}", name, a_form->GetFormID());
			}
			return std::format("{:08X} {}", a_form->GetFormID(), FormUtils::GetPluginName(a_form));
		}

		const char* KindName(I::TargetKind a_kind, bool a_merchant = false)
		{
			if (a_merchant) {
				return Tr("Merchant");
			}
			switch (a_kind) {
			case I::TargetKind::LeveledList:
				return Tr("Leveled list");
			case I::TargetKind::NPC:
				return Tr("NPC");
			default:
				return Tr("Container");
			}
		}

		void Select(RE::FormID a_id)
		{
			if (g.current == a_id) {
				return;
			}
			g.current = a_id;
			g.scannedFor = 0;
			g.nameFor = 0;
			g.cloneFor = 0;
			g.status.clear();
		}

		// ---- lists filled on the main thread ----

		void RefreshInventory()
		{
			{
				std::scoped_lock lk(g.m);
				if (g.inventoryBusy) {
					return;
				}
				g.inventoryBusy = true;
			}
			Core::QueueMainTask([] {
				std::vector<Row> rows;
				if (auto* pc = RE::PlayerCharacter::GetSingleton()) {
					for (const auto& [obj, data] : pc->GetInventory()) {
						if (obj && data.first > 0 && I::IsEditableItem(obj)) {
							Row r{ obj->GetFormID(), ItemLabel(obj->GetFormID()) };
							r.count = data.first;
							r.hay = FormUtils::ToLower(r.label);
							rows.push_back(std::move(r));
						}
					}
				}
				std::ranges::sort(rows, [](const Row& a, const Row& b) { return a.label < b.label; });
				std::scoped_lock lk(g.m);
				g.inventory = std::move(rows);
				g.inventoryBusy = false;
			});
		}

		void BuildIndex()
		{
			{
				std::scoped_lock lk(g.m);
				if (g.indexBusy || g.index) {
					return;
				}
				g.indexBusy = true;
			}
			Core::QueueMainTask([] {
				const auto t0 = std::chrono::steady_clock::now();
				auto       out = std::make_shared<Index>();
				if (auto* dh = RE::TESDataHandler::GetSingleton()) {
					std::unordered_map<std::string, int> at;
					for (auto* file : dh->files) {
						if (file) {
							std::string name{ file->GetFilename() };
							at.emplace(name, static_cast<int>(out->plugins.size()));
							out->plugins.push_back({ name, FormUtils::ToLower(name) });
						}
					}
					for (const auto type : I::ItemTypes()) {
						for (auto* form : dh->GetFormArray(type)) {
							if (!form || form->IsDeleted() || form->IsDynamicForm() || I::ItemForge::GetSingleton()->IsClone(form->GetFormID())) {
								continue;
							}
							const char* name = form->GetName();
							const auto  edid = FormUtils::GetEditorID(form);
							if ((!name || !*name) && edid.empty()) {
								continue;
							}
							Row r;
							r.id = form->GetFormID();
							r.label = !name || !*name ? edid : (edid.empty() ? std::string{ name } : std::format("{} [{}]", name, edid));
							r.type = type;
							r.note = FormUtils::GetPluginName(form);
							if (const auto it = at.find(r.note); it != at.end()) {
								r.plugin = it->second;
								++out->plugins[it->second].count;
							}
							r.hay = FormUtils::ToLower(std::format("{} {} {:08x}", r.label, r.note, r.id));
							out->rows.push_back(std::move(r));
						}
					}
					std::ranges::sort(out->rows, [](const Row& a, const Row& b) { return _stricmp(a.label.c_str(), b.label.c_str()) < 0; });
				}
				logger::info("[Items] Item index: {} items in {} ms.", out->rows.size(),
					std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
				std::scoped_lock lk(g.m);
				g.index = std::move(out);
				g.indexBusy = false;
			});
		}

		void BuildTargets()
		{
			{
				std::scoped_lock lk(g.m);
				if (g.targetsBusy || g.targetsReady) {
					return;
				}
				g.targetsBusy = true;
			}
			Core::QueueMainTask([] {
				std::vector<Row> rows;
				auto*            dh = RE::TESDataHandler::GetSingleton();
				if (dh) {
					std::set<RE::FormID> merchantChests;
					for (auto* f : dh->GetFormArray<RE::TESFaction>()) {
						auto* chest = f ? f->vendorData.merchantContainer : nullptr;
						auto* base = chest ? chest->GetBaseObject() : nullptr;
						if (base && base->Is(RE::FormType::Container) && merchantChests.insert(base->GetFormID()).second) {
							Row r{ base->GetFormID(), std::format("{} - {}", FormLabel(f), FormLabel(base)) };
							r.kind = I::TargetKind::Container;
							r.merchant = true;
							r.hay = FormUtils::ToLower(r.label);
							rows.push_back(std::move(r));
						}
					}
					for (auto* ll : dh->GetFormArray<RE::TESLevItem>()) {
						if (ll) {
							Row r{ ll->GetFormID(), FormLabel(ll) };
							r.kind = I::TargetKind::LeveledList;
							r.hay = FormUtils::ToLower(r.label);
							rows.push_back(std::move(r));
						}
					}
					for (auto* c : dh->GetFormArray<RE::TESObjectCONT>()) {
						if (c && !merchantChests.contains(c->GetFormID())) {
							Row r{ c->GetFormID(), FormLabel(c) };
							r.kind = I::TargetKind::Container;
							r.hay = FormUtils::ToLower(r.label);
							rows.push_back(std::move(r));
						}
					}
					for (auto* n : dh->GetFormArray<RE::TESNPC>()) {
						if (n && n->GetName() && *n->GetName()) {
							Row r{ n->GetFormID(), FormLabel(n) };
							r.kind = I::TargetKind::NPC;
							r.hay = FormUtils::ToLower(r.label);
							rows.push_back(std::move(r));
						}
					}
				}
				logger::info("[Items] Target index: {} leveled lists, containers, merchants and NPCs.", rows.size());
				std::scoped_lock lk(g.m);
				g.targets = std::move(rows);
				g.targetsBusy = false;
				g.targetsReady = true;
			});
		}

		void Rescan(RE::FormID a_item)
		{
			std::uint64_t gen;
			{
				std::scoped_lock lk(g.m);
				gen = ++g.scanGen;
				g.scanBusy = true;
			}
			Core::QueueMainTask([a_item, gen] {
				auto* forge = I::ItemForge::GetSingleton();
				auto  apps = forge->Appearances(a_item);
				auto  recs = forge->Recipes(a_item);
				std::map<RE::FormID, std::string> labels;
				for (const auto& a : apps) {
					labels[a.target] = FormLabel(RE::TESForm::LookupByID(a.target));
				}
				for (const auto& r : recs) {
					for (const auto& [id, n] : r.needs) {
						labels[id] = ItemLabel(id);
					}
				}
				std::scoped_lock lk(g.m);
				if (gen != g.scanGen) {
					return;
				}
				g.appearances = std::move(apps);
				g.recipes = std::move(recs);
				g.labels = std::move(labels);
				g.scannedFor = a_item;
				g.scanBusy = false;
			});
		}

		// ---- pickers ----

		// Plugin filter: a button that opens a searchable list of the plugins that bring items.
		void DrawPluginFilter(const Index& a_index, float a_width)
		{
			std::string current = Tr("All plugins");
			for (const auto& p : a_index.plugins) {
				if (p.lower == g.plugin) {
					current = std::format("{} ({})", p.name, p.count);
				}
			}
			if (ImGui::Button(std::format("{}  v###itPlugin", current).c_str(), ImVec2(a_width, 0.0f))) {
				g.pluginQuery[0] = '\0';
				ImGui::OpenPopup("##itPluginList");
			}
			Widgets::Tooltip(Tr("Show only the items a plugin brings"));
			ImGui::SetNextWindowSizeConstraints(ImVec2(320.0f, 0.0f), ImVec2(560.0f, 480.0f));
			if (!ImGui::BeginPopup("##itPluginList")) {
				return;
			}
			if (ImGui::IsWindowAppearing()) {
				ImGui::SetKeyboardFocusHere();
			}
			ImGui::SetNextItemWidth(-1.0f);
			const bool enter = ImGui::InputTextWithHint("##itPluginFind", Tr("Find a plugin"), g.pluginQuery, sizeof(g.pluginQuery),
				ImGuiInputTextFlags_EnterReturnsTrue);
			const auto needle = FormUtils::ToLower(FormUtils::Trim(g.pluginQuery));
			if (ImGui::BeginChild("##itPlugins", ImVec2(420.0f, 380.0f))) {
				if (needle.empty() && ImGui::Selectable(TrF("All plugins ({})", a_index.rows.size()).c_str(), g.plugin.empty())) {
					g.plugin.clear();
					ImGui::CloseCurrentPopup();
				}
				bool first = true;
				for (const auto& p : a_index.plugins) {
					if (p.count == 0 || (!needle.empty() && p.lower.find(needle) == std::string::npos)) {
						continue;
					}
					const bool take = enter && !needle.empty() && std::exchange(first, false);
					if (ImGui::Selectable(p.name.c_str(), p.lower == g.plugin) || take) {
						g.plugin = p.lower;
						ImGui::CloseCurrentPopup();
					}
					const auto n = std::to_string(p.count);
					ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(n.c_str()).x);
					ImGui::TextColored(Theme::kMuted, "%s", n.c_str());
				}
			}
			ImGui::EndChild();
			ImGui::EndPopup();
		}

		void DrawTypeFilter(float a_width)
		{
			using B = Building::BuildCatalog;
			ImGui::SetNextItemWidth(a_width);
			if (ImGui::BeginCombo("##itType", g.type == RE::FormType::None ? Tr("All types") : Tr(B::TypeLabel(g.type)))) {
				if (ImGui::Selectable(Tr("All types"), g.type == RE::FormType::None)) {
					g.type = RE::FormType::None;
				}
				for (const auto t : I::ItemTypes()) {
					if (ImGui::Selectable(Tr(B::TypeLabel(t)), g.type == t)) {
						g.type = t;
					}
				}
				ImGui::EndCombo();
			}
		}

		// The list of items to pick from: any mod's, the inventory's or the clones. True: one was picked.
		bool DrawBrowser(const ImVec2& a_size)
		{
			if (!g.sourceLoaded) {
				g.sourceLoaded = true;
				g.source = static_cast<Source>(Settings::GetSingleton()->Get().itemSource);
			}
			// The inventory may have changed while the list was out of sight.
			const int frame = ImGui::GetFrameCount();
			if (frame > g.listFrame + 1 && g.source == Source::Inventory) {
				RefreshInventory();
			}
			g.listFrame = frame;

			const auto chip = [](Source a_s, const char* a_label) {
				if (Widgets::Chip(a_label, g.source == a_s)) {
					g.source = a_s;
					Settings::GetSingleton()->Edit().itemSource = static_cast<int>(a_s);
					Settings::GetSingleton()->SaveAsync();
					if (a_s == Source::Inventory) {
						RefreshInventory();
					}
				}
			};
			chip(Source::Inventory, Tr("Inventory"));
			ImGui::SameLine();
			chip(Source::Mods, Tr("From mods"));
			ImGui::SameLine();
			chip(Source::Clones, Tr("Clones"));

			std::shared_ptr<const Index> index;
			{
				std::scoped_lock lk(g.m);
				index = g.index;
			}
			if (g.source == Source::Mods) {
				BuildIndex();
				if (!index) {
					ImGui::TextColored(Theme::kMuted, "%s", Tr("Building the list of items..."));
					return false;
				}
				const float avail = a_size.x > 0.0f ? a_size.x : ImGui::GetContentRegionAvail().x;
				DrawPluginFilter(*index, avail * 0.62f);
				ImGui::SameLine();
				DrawTypeFilter(avail - avail * 0.62f - ImGui::GetStyle().ItemSpacing.x);
			}
			Widgets::SearchBox("##itemSearch", g.search, sizeof(g.search), Tr("Search items..."), a_size.x > 0.0f ? a_size.x : -1.0f);
			const auto q = Widgets::ParseQuery(g.search);

			const auto filter = [&](const std::vector<Row>& a_rows, bool a_mods, int a_plugin) {
				std::vector<std::pair<int, const Row*>> hits;
				for (const auto& r : a_rows) {
					if (a_mods && ((g.type != RE::FormType::None && r.type != g.type) || (!g.plugin.empty() && r.plugin != a_plugin))) {
						continue;
					}
					if (const int s = q.Empty() ? 0 : Widgets::MatchScore(r.hay, q); s >= 0) {
						hits.emplace_back(s, &r);
					}
				}
				if (!q.Empty()) {
					std::ranges::stable_sort(hits, [](const auto& a, const auto& b) { return a.first > b.first; });
				}
				std::vector<Row> out;
				out.reserve(hits.size());
				for (const auto& [s, r] : hits) {
					out.push_back(*r);
				}
				return out;
			};
			if (g.source == Source::Mods) {
				const auto key = std::format("{}|{}|{}", g.plugin, static_cast<int>(g.type), g.search);
				if (g.shownKey != key || g.shownIndex != index) {
					int plugin = -1;
					for (std::size_t i = 0; i < index->plugins.size(); ++i) {
						if (index->plugins[i].lower == g.plugin) {
							plugin = static_cast<int>(i);
						}
					}
					g.shown = filter(index->rows, true, plugin);
					g.shownKey = key;
					g.shownIndex = index;
				}
			} else {
				g.shownIndex.reset();
				if (g.source == Source::Inventory) {
					std::scoped_lock lk(g.m);
					g.shown = filter(g.inventory, false, -1);
				} else {
					std::vector<Row> rows;
					for (const auto& c : I::ItemForge::GetSingleton()->Clones()) {
						Row r{ c.formID, ItemLabel(c.formID) };
						r.hay = FormUtils::ToLower(r.label);
						rows.push_back(std::move(r));
					}
					g.shown = filter(rows, false, -1);
				}
			}

			ImGui::TextColored(Theme::kMuted, "%s", TrF("{} item(s)", g.shown.size()).c_str());
			RE::FormID picked = 0;
			if (ImGui::BeginChild("##pickList", a_size, ImGuiChildFlags_Borders)) {
				ImGuiListClipper clip;
				clip.Begin(static_cast<int>(g.shown.size()));
				while (clip.Step()) {
					for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
						const auto& r = g.shown[i];
						ImGui::PushID(static_cast<int>(r.id));
						const auto text = r.count > 1 ? std::format("{}  x{}", r.label, r.count) : r.label;
						if (ImGui::Selectable("##row", r.id == g.current)) {
							picked = r.id;
						}
						// The name is cut where the plugin's name starts.
						const ImVec2 p0 = ImGui::GetItemRectMin(), p1 = ImGui::GetItemRectMax();
						const float  noteW = r.note.empty() || !g.plugin.empty() ? 0.0f : ImGui::CalcTextSize(r.note.c_str()).x + 12.0f;
						auto*        dl = ImGui::GetWindowDrawList();
						dl->PushClipRect(p0, ImVec2(p1.x - noteW, p1.y), true);
						dl->AddText(p0, ImGui::GetColorU32(ImGuiCol_Text), text.c_str());
						dl->PopClipRect();
						if (noteW > 0.0f) {
							dl->AddText(ImVec2(p1.x - noteW + 8.0f, p0.y), ImGui::GetColorU32(Theme::kMuted), r.note.c_str());
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("%s\n%s %08X", text.c_str(), r.note.c_str(), r.id);
						}
						ImGui::PopID();
					}
				}
				if (g.shown.empty()) {
					ImGui::TextColored(Theme::kMuted, "%s", g.source == Source::Clones ? Tr("No clones yet.") : Tr("Nothing found."));
				}
			}
			ImGui::EndChild();
			if (picked != 0) {
				Select(picked);
			}
			return picked != 0;
		}

		void DrawPickPopup()
		{
			if (!ImGui::BeginPopup("itemPick")) {
				return;
			}
			if (ImGui::IsWindowAppearing() && g.source == Source::Inventory) {
				RefreshInventory();
			}
			if (DrawBrowser(ImVec2(620.0f, 400.0f))) {
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		// ---- tabs ----

		void DrawStats(RE::TESForm* a_form)
		{
			auto*      forge = I::ItemForge::GetSingleton();
			const auto id = a_form->GetFormID();

			if (a_form->As<RE::TESFullName>()) {
				if (g.nameFor != id || g.nameSeen != a_form->GetName()) {  // another item, or undone
					g.nameSeen = a_form->GetName();
					std::snprintf(g.nameBuf, sizeof(g.nameBuf), "%s", a_form->GetName());
					g.nameFor = id;
				}
				ImGui::AlignTextToFramePadding();
				ImGui::TextUnformatted(Tr("Name"));
				ImGui::SameLine(150.0f);
				ImGui::SetNextItemWidth(-60.0f);
				if (ImGui::InputText("##name", g.nameBuf, sizeof(g.nameBuf), ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit()) {
					forge->SetName(id, g.nameBuf);
				}
				if (forge->IsNameEdited(id)) {
					ImGui::SameLine();
					if (ImGui::SmallButton(std::format("{}##name", Tr("Reset")).c_str())) {
						forge->ResetName(id);
						g.nameFor = 0;
					}
					if (const auto o = forge->OriginalName(id)) {
						Widgets::Tooltip(TrF("Original: {}", *o).c_str());
					}
				}
			}

			if (!ImGui::BeginTable("##stats", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
				return;
			}
			ImGui::TableSetupColumn(Tr("Stat"), ImGuiTableColumnFlags_WidthFixed, 140.0f);
			ImGui::TableSetupColumn(Tr("Now"));
			ImGui::TableSetupColumn(Tr("Original"), ImGuiTableColumnFlags_WidthFixed, 90.0f);
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, Widgets::ButtonsWidth({ Tr("Reset") }));
			ImGui::TableHeadersRow();
			for (const auto& f : I::Fields()) {
				if (!I::Supports(a_form, f.field)) {
					continue;
				}
				const auto cur = I::Read(a_form, f.field).value_or(0.0);
				const bool edited = forge->IsEdited(id, f.field);
				ImGui::PushID(static_cast<int>(f.field));
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::AlignTextToFramePadding();
				ImGui::TextColored(edited ? Theme::kAccent : ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s", Tr(f.label));
				Widgets::Tooltip(Tr(f.tooltip));
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(-1.0f);
				double v = cur;
				const bool changed = f.integer
					? ImGui::InputDouble("##v", &v, 1.0, 10.0, "%.0f")
					: ImGui::InputDouble("##v", &v, 0.1, 1.0, "%.2f");
				if (changed && std::abs(v - cur) > 1e-9) {
					forge->SetField(id, f.field, v);
				}
				ImGui::TableNextColumn();
				if (const auto o = forge->Original(id, f.field); o && edited) {
					ImGui::TextColored(Theme::kMuted, f.integer ? "%.0f" : "%.2f", *o);
				}
				ImGui::TableNextColumn();
				if (edited && ImGui::SmallButton(Tr("Reset"))) {
					forge->ResetField(id, f.field);
				}
				ImGui::PopID();
			}
			ImGui::EndTable();

			if (a_form->Is(RE::FormType::Armor)) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Armor you already wear shows the new rating after you take it off and put it on again."));
			}
			ImGui::Spacing();
			if (ImGui::Button(Tr("Give me one"))) {
				Core::QueueMainTask([id] {
					auto* pc = RE::PlayerCharacter::GetSingleton();
					auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(id);
					if (pc && obj) {
						pc->AddObjectToContainer(obj, nullptr, 1, nullptr);
					}
				});
			}
			Widgets::Tooltip(Tr("Adds one to your inventory, to try it."));
			if (forge->EditCount(id) > 0) {
				ImGui::SameLine();
				if (ImGui::Button(Tr("Reset all stats"))) {
					forge->ResetAll(id);
					g.nameFor = 0;
				}
			}
		}

		void DrawWhere(RE::TESForm* a_form)
		{
			auto*      forge = I::ItemForge::GetSingleton();
			const auto id = a_form->GetFormID();
			bool       busy;
			{
				std::scoped_lock lk(g.m);
				busy = g.scanBusy;
			}
			if (g.scannedFor != id && !busy) {
				Rescan(id);
			}
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Leveled lists decide loot, merchant stock and NPC gear. Chests that were already filled change only after their cell resets."));

			std::vector<I::Appearance>    apps;
			std::map<RE::FormID, std::string> labels;
			{
				std::scoped_lock lk(g.m);
				apps = g.appearances;
				labels = g.labels;
			}
			const float listH = std::max(120.0f, ImGui::GetContentRegionAvail().y * 0.45f);
			if (ImGui::BeginTable("##where", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV, ImVec2(0, listH))) {
				ImGui::TableSetupScrollFreeze(0, 1);
				ImGui::TableSetupColumn(Tr("Where"));
				ImGui::TableSetupColumn(Tr("Kind"), ImGuiTableColumnFlags_WidthFixed, 100.0f);
				ImGui::TableSetupColumn(Tr("Level"), ImGuiTableColumnFlags_WidthFixed, 50.0f);
				ImGui::TableSetupColumn(Tr("Count"), ImGuiTableColumnFlags_WidthFixed, 50.0f);
				ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 30.0f);
				ImGui::TableHeadersRow();
				int row = 0;
				for (const auto& a : apps) {
					ImGui::PushID(row++);
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					const auto lit = labels.find(a.target);
					const auto& text = lit != labels.end() ? lit->second : std::string{};
					if (a.krypton) {
						ImGui::TextColored(Theme::kAccent, "%s", text.c_str());
						Widgets::Tooltip(a.inherited ? Tr("Added by Krypton: the clone follows its template here.") : a.rule.empty() ? Tr("Added by the mod of an exported project.") : Tr("Added by a Krypton rule."));
					} else {
						ImGui::TextUnformatted(text.c_str());
					}
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(KindName(a.kind));
					ImGui::TableNextColumn();
					if (a.kind == I::TargetKind::LeveledList) {
						ImGui::Text("%u", a.level);
					}
					ImGui::TableNextColumn();
					ImGui::Text("%u", a.count);
					ImGui::TableNextColumn();
					if (!a.rule.empty() && ImGui::SmallButton("x")) {
						forge->RemoveDistribution(a.rule);
						g.scannedFor = 0;
					}
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
			if (busy) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Looking through the load order..."));
			} else if (apps.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("This item is in no leveled list, container or NPC inventory."));
			}

			// ---- add ----
			Widgets::SectionTitle(Tr("Add it to"));
			BuildTargets();
			const char* filters[] = { Tr("All"), Tr("Leveled lists"), Tr("Merchants"), Tr("Containers"), Tr("NPCs") };
			for (int i = 0; i < 5; ++i) {
				if (i) {
					ImGui::SameLine();
				}
				if (Widgets::Chip(filters[i], g.targetFilter == i)) {
					g.targetFilter = i;
				}
			}
			Widgets::SearchBox("##targetSearch", g.targetSearch, sizeof(g.targetSearch), Tr("Search lists, merchants, containers, NPCs..."));
			const auto q = Widgets::ParseQuery(g.targetSearch);
			std::vector<std::pair<int, Row>> shown;
			std::string                      pickedLabel;
			I::TargetKind                    pickedKind = I::TargetKind::Container;
			{
				std::scoped_lock lk(g.m);
				if (!g.targetsReady) {
					ImGui::TextColored(Theme::kMuted, "%s", Tr("Building the list of places..."));
				}
				for (const auto& r : g.targets) {
					if (r.id == g.addTarget) {
						pickedLabel = r.label;
						pickedKind = r.kind;
					}
					const bool pass = g.targetFilter == 0 ||
					                  (g.targetFilter == 1 && r.kind == I::TargetKind::LeveledList) ||
					                  (g.targetFilter == 2 && r.merchant) ||
					                  (g.targetFilter == 3 && r.kind == I::TargetKind::Container && !r.merchant) ||
					                  (g.targetFilter == 4 && r.kind == I::TargetKind::NPC);
					if (!pass) {
						continue;
					}
					const int s = q.Empty() ? 0 : Widgets::MatchScore(r.hay, q);
					if (s >= 0 && (!q.Empty() || g.targetFilter == 2)) {
						shown.emplace_back(s, r);
					}
				}
			}
			std::ranges::stable_sort(shown, [](const auto& a, const auto& b) { return a.first > b.first; });
			const float pickH = std::max(90.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 4.5f);
			if (ImGui::BeginChild("##targets", ImVec2(0, pickH), ImGuiChildFlags_Borders)) {
				ImGuiListClipper clip;
				clip.Begin(static_cast<int>(std::min<std::size_t>(shown.size(), 3000)));
				while (clip.Step()) {
					for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
						const auto& r = shown[i].second;
						ImGui::PushID(static_cast<int>(r.id));
						if (ImGui::Selectable(std::format("{}  ({})", r.label, KindName(r.kind, r.merchant)).c_str(), r.id == g.addTarget)) {
							g.addTarget = r.id;
						}
						ImGui::PopID();
					}
				}
				if (shown.empty() && q.Empty() && g.targetFilter != 2) {
					ImGui::TextColored(Theme::kMuted, "%s", Tr("Type to search, or pick Merchants."));
				}
			}
			ImGui::EndChild();

			ImGui::BeginDisabled(g.addTarget == 0);
			if (pickedKind == I::TargetKind::LeveledList) {
				ImGui::SetNextItemWidth(90.0f);
				ImGui::InputInt(Tr("Level"), &g.addLevel);
				Widgets::Tooltip(Tr("Lowest player level at which it can be picked."));
				ImGui::SameLine();
			}
			ImGui::SetNextItemWidth(90.0f);
			ImGui::InputInt(Tr("Count"), &g.addCount);
			g.addLevel = std::clamp(g.addLevel, 1, 255);
			g.addCount = std::clamp(g.addCount, 1, 1000);
			ImGui::SameLine();
			if (Widgets::PrimaryButton(Tr("Add"))) {
				auto* target = RE::TESForm::LookupByID(g.addTarget);
				forge->AddDistribution({ forge->SpecOf(a_form), forge->SpecOf(target), static_cast<std::uint16_t>(g.addLevel), static_cast<std::uint16_t>(g.addCount) });
				g.scannedFor = 0;
			}
			ImGui::EndDisabled();
			if (!pickedLabel.empty()) {
				ImGui::SameLine();
				ImGui::TextColored(Theme::kMuted, "%s", pickedLabel.c_str());
			}
		}

		void DrawRecipes(RE::TESForm* a_form)
		{
			auto*      forge = I::ItemForge::GetSingleton();
			const auto id = a_form->GetFormID();
			if (g.scannedFor != id) {
				bool busy;
				{
					std::scoped_lock lk(g.m);
					busy = g.scanBusy;
				}
				if (!busy) {
					Rescan(id);
				}
			}
			if (const auto c = forge->GetClone(id)) {
				bool rec = c->recipes;
				ImGui::BeginDisabled(c->fromMod);
				if (ImGui::Checkbox(Tr("Use copies of the template's recipes"), &rec)) {
					forge->SetCloneOptions(id, c->sameLists, rec);
					g.scannedFor = 0;
				}
				ImGui::EndDisabled();
				Widgets::Tooltip(Tr("The clone can be made at the forge and improved like the item it was copied from."));
			}
			std::vector<I::RecipeView>        recs;
			std::map<RE::FormID, std::string> labels;
			{
				std::scoped_lock lk(g.m);
				recs = g.recipes;
				labels = g.labels;
			}
			if (recs.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("No recipe makes or improves this item."));
				return;
			}
			for (const auto& r : recs) {
				ImGui::PushID(static_cast<int>(r.formID));
				const bool temper = r.bench.find("Sharpening") != std::string::npos || r.bench.find("ArmorTable") != std::string::npos;
				ImGui::TextColored(r.krypton ? Theme::kAccent : Theme::kFormTint, "%s", temper ? Tr("Improve") : Tr("Make"));
				ImGui::SameLine();
				ImGui::TextColored(Theme::kMuted, "%s  %08X", r.bench.c_str(), r.formID);
				for (const auto& [ing, n] : r.needs) {
					const auto it = labels.find(ing);
					ImGui::BulletText("%d x %s", n, it != labels.end() ? it->second.c_str() : "?");
				}
				ImGui::PopID();
			}
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Recipe conditions (perks) are kept as the original has them."));
		}

		void DrawClone(RE::TESForm* a_form)
		{
			auto*      forge = I::ItemForge::GetSingleton();
			const auto id = a_form->GetFormID();

			if (const auto c = forge->GetClone(id)) {
				ImGui::TextColored(Theme::kAccent, "%s", Tr("This item is a Krypton clone."));
				ImGui::Text("%s %s", Tr("Template:"), ItemLabel(c->templateID).c_str());
				ImGui::SameLine();
				if (ImGui::SmallButton(Tr("Open template"))) {
					Select(c->templateID);
					return;
				}
				ImGui::Text("EditorID: %s   FormID: %08X", c->editorID.c_str(), c->formID);
				if (c->fromMod) {
					ImGui::PushTextWrapPos(0.0f);
					ImGui::TextColored(Theme::kMuted, "%s", Tr("It comes from the mod of an exported project. Its stats can be changed here; to delete it, switch the mod off and let Krypton show the project again."));
					ImGui::PopTextWrapPos();
				}
				ImGui::BeginDisabled(c->fromMod);
				bool lists = c->sameLists;
				if (ImGui::Checkbox(Tr("Also appear wherever the template appears"), &lists)) {
					forge->SetCloneOptions(id, lists, c->recipes);
					g.scannedFor = 0;
				}
				Widgets::Tooltip(Tr("Added next to the template in every leveled list and container, with the same level and count."));
				ImGui::Spacing();
				if (Widgets::DangerButton(Tr("Delete clone"))) {
					Widgets::Confirm(Tr("Delete clone"),
						Tr("The clone disappears from every inventory and container after the next launch. Save to make it final."),
						Tr("Delete"), [id] { I::ItemForge::GetSingleton()->DeleteClone(id); });
				}
				ImGui::EndDisabled();
				ImGui::Separator();
			}

			if (!forge->PlaceholderLoaded()) {
				ImGui::TextWrapped("%s", TrF("New items need the empty plugin {} in the load order: their FormIDs live in it, so they stay in your saves.", I::kPlaceholderName).c_str());
				if (forge->PlaceholderFileExists()) {
					ImGui::TextColored(Theme::kWarn, "%s", Tr("The plugin exists but is not enabled. Enable it in Mod Organizer (anywhere in the load order) and restart the game."));
				} else if (Widgets::PrimaryButton(TrF("Create {}", I::kPlaceholderName).c_str())) {
					std::string err;
					const auto  path = forge->CreatePlaceholder(err);
					g.status = path.empty() ? TrF("Could not create it: {}", err) : TrF("Created {}. Enable it in Mod Organizer and restart the game.", FormUtils::PathToUtf8(path));
				}
				if (!g.status.empty()) {
					ImGui::TextWrapped("%s", g.status.c_str());
				}
				return;
			}

			Widgets::SectionTitle(Tr("New item from this one"));
			if (g.cloneFor != id) {
				g.cloneFor = id;
				auto base = FormUtils::GetEditorID(a_form);
				if (base.empty()) {
					base = std::format("Item{:06X}", id & 0xFFFFFF);
				}
				std::string edid = "KR_" + base;
				for (int n = 2; forge->EditorIDTaken(edid); ++n) {
					edid = std::format("KR_{}{}", base, n);
				}
				std::snprintf(g.cloneEditorID, sizeof(g.cloneEditorID), "%s", edid.c_str());
				std::snprintf(g.cloneName, sizeof(g.cloneName), "%s", a_form->GetName());
			}
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputTextWithHint("##cname", Tr("Name"), g.cloneName, sizeof(g.cloneName));
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputTextWithHint("##cedid", "EditorID", g.cloneEditorID, sizeof(g.cloneEditorID), ImGuiInputTextFlags_CharsNoBlank);
			const bool taken = forge->EditorIDTaken(g.cloneEditorID);
			if (taken) {
				ImGui::TextColored(Theme::kBad, "%s", Tr("This EditorID is already used."));
			}
			ImGui::Checkbox(Tr("Also appear wherever the template appears"), &g.cloneLists);
			Widgets::Tooltip(Tr("Added next to the template in every leveled list and container, with the same level and count."));
			ImGui::Checkbox(Tr("Use copies of the template's recipes"), &g.cloneRecipes);
			Widgets::Tooltip(Tr("The clone can be made at the forge and improved like the item it was copied from."));
			ImGui::BeginDisabled(taken || !*g.cloneEditorID);
			if (Widgets::PrimaryButton(Tr("Clone"))) {
				const std::string edid = g.cloneEditorID;
				const std::string name = g.cloneName;
				const bool        lists = g.cloneLists;
				const bool        recipes = g.cloneRecipes;
				Core::QueueMainTask([id, edid, name, lists, recipes] {
					std::string err;
					const auto  made = I::ItemForge::GetSingleton()->Clone(id, edid, name, lists, recipes, err);
					std::scoped_lock lk(g.m);
					if (made) {
						g.pendingSelect = made;
						g.toast = TrF("Created {}", edid);
					} else {
						g.toast = TrF("Could not clone: {}", Tr(err.c_str()));
					}
				});
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::TextColored(Theme::kMuted, "%s", TrF("{} free FormIDs", forge->FreeCloneSlots()).c_str());
		}

		void Draw()
		{
			auto* forge = I::ItemForge::GetSingleton();
			if (const auto p = g.pendingSelect.exchange(0)) {
				Select(p);
			}
			if (forge->IsGoneClone(g.current)) {  // deleted, or its creation undone
				Select(0);
			}
			if (const auto rev = forge->ListRevision(); rev != g.listRevision) {
				g.listRevision = rev;
				g.scannedFor = 0;
			}
			{
				std::scoped_lock lk(g.m);
				if (!g.toast.empty()) {
					Widgets::Notify(g.toast);
					g.toast.clear();
				}
			}

			if (Widgets::PrimaryButton(Tr("Pick item..."))) {
				ImGui::OpenPopup("itemPick");
			}
			Widgets::Tooltip(Tr("Items of any mod in the load order, your inventory, or your clones."));
			if (g.current != 0) {
				ImGui::SameLine();
				if (ImGui::Button(Tr("Back to the list"))) {
					Select(0);
				}
			}
			DrawPickPopup();
			ImGui::SameLine();
			ImGui::BeginDisabled(!forge->Dirty());
			if (Widgets::PrimaryButton(std::format("{}##items", Tr("Save")).c_str())) {
				Save();
			}
			Widgets::Tooltip(Tr("Saves the changes of all items (Ctrl+S). Ctrl+Z takes back the last one."));
			ImGui::SameLine();
			if (ImGui::Button(std::format("{}##items", Tr("Discard")).c_str())) {
				Discard();
			}
			ImGui::EndDisabled();

			auto* form = RE::TESForm::LookupByID(g.current);
			if (!form || !I::IsEditableItem(form)) {
				ImGui::Spacing();
				ImGui::TextWrapped("%s", Tr("Choose an item below. Its stats change for every copy in the game. For an item lying in the world, click it and press Item stats."));
				const auto edited = forge->EditedForms();
				const auto clones = forge->Clones();
				if (!edited.empty() || !clones.empty()) {
					Widgets::SectionTitle(Tr("Changed by Krypton"));
					for (const auto c : clones) {
						if (ImGui::Selectable(std::format("{}  ({})##c{:X}", ItemLabel(c.formID), Tr("clone"), c.formID).c_str())) {
							Select(c.formID);
						}
					}
					for (const auto e : edited) {
						if (!forge->IsClone(e) && ImGui::Selectable(std::format("{}##e{:X}", ItemLabel(e), e).c_str())) {
							Select(e);
						}
					}
				}
				DrawBrowser(ImVec2(0.0f, std::max(260.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 4.5f)));
				return;
			}

			ImGui::Spacing();
			ImGui::TextColored(Theme::kFormTint, "%s", ItemLabel(g.current).c_str());
			ImGui::SameLine();
			ImGui::TextColored(Theme::kMuted, "%s  %s", FormUtils::GetFormTypeName(form->GetFormType()).c_str(), forge->SpecOf(form).c_str());

			if (ImGui::BeginTabBar("##itemTabs")) {
				const char* names[] = { Tr("Stats"), Tr("Where it appears"), Tr("Recipes"), Tr("Clone") };
				for (int i = 0; i < 4; ++i) {
					if (ImGui::BeginTabItem(names[i])) {
						g.tab = i;
						switch (i) {
						case 0:
							DrawStats(form);
							break;
						case 1:
							DrawWhere(form);
							break;
						case 2:
							DrawRecipes(form);
							break;
						default:
							DrawClone(form);
							break;
						}
						ImGui::EndTabItem();
					}
				}
				ImGui::EndTabBar();
			}
		}
	}

	void Open(RE::FormID a_item)
	{
		Select(a_item);
		PanelRegistry::GetSingleton()->ToItems(true);
	}

	bool Save()
	{
		std::string err;
		std::string note;
		const bool  ok = I::ItemForge::GetSingleton()->Save(err, &note);
		Widgets::Notify(ok ? std::string{ Tr("Item changes saved.") } : TrF("Save failed: {}", err));
		Widgets::Notify(note);  // last: the status line shows the newest one
		return ok;
	}

	void Discard()
	{
		I::ItemForge::GetSingleton()->Discard();
		g.nameFor = 0;
		g.scannedFor = 0;
	}

	bool Unsaved() { return I::ItemForge::GetSingleton()->Dirty(); }

	void Register()
	{
		PanelRegistry::GetSingleton()->Add({ .id = "ItemTab", .group = TrN("Items"), .title = TrN("Items"),
			.tooltip = TrN("Stats of weapons, armor and other items; new items cloned from them; loot lists and recipes."),
			.order = 350, .needs = PanelNeeds::Always, .place = PanelPlace::Items,
			.badge = [](const PanelContext&) { return static_cast<int>(I::ItemForge::GetSingleton()->EditCount(g.current)); },
			.dirty = [](const PanelContext&) { return I::ItemForge::GetSingleton()->Dirty(); },
			.draw = [](const PanelContext&) { Draw(); } });
	}
}
