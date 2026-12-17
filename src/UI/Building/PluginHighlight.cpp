#include "Building/Clearance.h"
#include "Core/MainTask.h"
#include "UI/BuildUI.h"
#include "UI/Localization.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"

// Plugin colors: the objects around the player outlined in the color of the plugin that added them
// (or last changed them), with a legend to show / hide each plugin. Drawn over the scene, nothing in
// the game is changed. The list is gathered on the main thread twice a second.

namespace Krypton::UI::PluginHighlight
{
	namespace
	{
		namespace B = Krypton::Building;

		constexpr std::size_t kMaxBoxes = 600;
		constexpr auto        kRefresh = std::chrono::milliseconds(500);

		struct Item
		{
			std::array<RE::NiPoint3, 8> corners;
			std::uint16_t               plugin{ 0 };
			float                       dist{ 0.0f };
		};

		struct PluginRow
		{
			std::string name;
			std::size_t count{ 0 };
			std::size_t order{ 0 };  // load order position, for stable colors
		};

		struct Shared
		{
			std::mutex             lock;
			std::vector<Item>      items;
			std::vector<PluginRow> plugins;
		};

		Shared& Data()
		{
			static Shared s;
			return s;
		}

		struct Settings
		{
			bool                  enabled{ false };
			bool                  lastChange{ false };  // color by the last plugin that changed the object
			bool                  labels{ false };
			float                 radius{ 2500.0f };
			std::set<std::string> hidden;
		};

		Settings& Opt()
		{
			static Settings s;
			return s;
		}

		std::atomic<bool>                     g_pending{ false };
		std::chrono::steady_clock::time_point g_last{};

		ImU32 ColorOf(std::size_t a_order, float a_alpha = 1.0f)
		{
			// Golden-ratio hues: neighbours in the load order get far-apart colors.
			const float h = std::fmod(0.13f + static_cast<float>(a_order) * 0.618034f, 1.0f);
			float       r, g, b;
			ImGui::ColorConvertHSVtoRGB(h, 0.75f, 1.0f, r, g, b);
			return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a_alpha));
		}

		void Collect(float a_radius, bool a_lastChange)
		{
			auto* tes = RE::TES::GetSingleton();
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!tes || !player || !dh) {
				return;
			}
			std::unordered_map<std::string, std::size_t> order;
			std::size_t                                  i = 0;
			for (auto* f : dh->files) {
				if (f) {
					order.emplace(std::string{ f->GetFilename() }, i++);
				}
			}
			std::vector<Item>                            items;
			std::vector<PluginRow>                       plugins;
			std::unordered_map<std::string, std::uint16_t> index;
			const auto                                   origin = player->GetPosition();
			tes->ForEachReferenceInRange(player, a_radius, [&](RE::TESObjectREFR* a_ref) {
				if (!a_ref || a_ref == player || a_ref->IsDisabled() || a_ref->IsDeleted() || !a_ref->Get3D()) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				auto* base = a_ref->GetBaseObject();
				if (!base) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				const auto box = B::MakeBox(base, a_ref->GetPosition(), a_ref->GetAngle(), a_ref->GetScale());
				if (box.Radius() < 1.0f) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				std::string name;
				if (a_ref->IsDynamicForm()) {
					name = "(created in game)";
				} else if (auto* file = a_ref->GetFile(a_lastChange ? -1 : 0); file) {
					name = file->GetFilename();
				} else {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				auto [it, added] = index.try_emplace(name, static_cast<std::uint16_t>(plugins.size()));
				if (added) {
					const auto o = order.find(name);
					plugins.push_back({ name, 0, o != order.end() ? o->second : order.size() + plugins.size() });
				}
				++plugins[it->second].count;
				Item item;
				item.plugin = it->second;
				item.dist = box.center.GetDistance(origin);
				int c = 0;
				for (const float sx : { -1.0f, 1.0f }) {
					for (const float sy : { -1.0f, 1.0f }) {
						for (const float sz : { -1.0f, 1.0f }) {
							item.corners[c++] = box.center + box.axis[0] * (box.half.x * sx) + box.axis[1] * (box.half.y * sy) + box.axis[2] * (box.half.z * sz);
						}
					}
				}
				items.push_back(item);
				return RE::BSContainer::ForEachResult::kContinue;
			});
			std::ranges::sort(items, {}, &Item::dist);
			if (items.size() > kMaxBoxes) {
				items.resize(kMaxBoxes);
			}
			auto& d = Data();
			std::scoped_lock lk(d.lock);
			d.items = std::move(items);
			d.plugins = std::move(plugins);
		}

		void RequestCollect()
		{
			const auto now = std::chrono::steady_clock::now();
			if (now - g_last < kRefresh || g_pending.exchange(true)) {
				return;
			}
			g_last = now;
			const float radius = Opt().radius;
			const bool  last = Opt().lastChange;
			Core::QueueMainTask([radius, last]() {
				Collect(radius, last);
				g_pending.store(false);
			});
		}
	}

	void DrawSection()
	{
		auto& o = Opt();
		if (!ImGui::CollapsingHeader(Tr("Plugin colors###buildPluginColors"))) {
			return;
		}
		ImGui::Checkbox(Tr("Outline objects by plugin"), &o.enabled);
		Widgets::Tooltip(Tr("Draws a box around every object near you in the color of its plugin. Nothing in the game changes."));
		ImGui::BeginDisabled(!o.enabled);
		ImGui::SetNextItemWidth(200.0f);
		ImGui::SliderFloat(Tr("Distance##phR"), &o.radius, 500.0f, 8000.0f, "%.0f");
		if (ImGui::RadioButton(Tr("Plugin that added it"), !o.lastChange)) {
			o.lastChange = false;
			g_last = {};
		}
		ImGui::SameLine();
		if (ImGui::RadioButton(Tr("Last plugin that changed it"), o.lastChange)) {
			o.lastChange = true;
			g_last = {};
		}
		ImGui::Checkbox(Tr("Plugin names on the boxes"), &o.labels);

		std::vector<PluginRow> plugins;
		{
			auto&            d = Data();
			std::scoped_lock lk(d.lock);
			plugins = d.plugins;
		}
		std::ranges::sort(plugins, {}, &PluginRow::order);
		if (o.enabled && !plugins.empty()) {
			if (ImGui::SmallButton(Tr("Show all##ph"))) {
				o.hidden.clear();
			}
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Hide all##ph"))) {
				for (const auto& p : plugins) {
					o.hidden.insert(p.name);
				}
			}
			if (ImGui::BeginChild("##phList", ImVec2(0.0f, std::min(200.0f, 24.0f * plugins.size() + 8.0f)), ImGuiChildFlags_Borders)) {
				for (const auto& p : plugins) {
					ImGui::PushID(p.name.c_str());
					bool shown = !o.hidden.contains(p.name);
					if (ImGui::Checkbox("##on", &shown)) {
						if (shown) {
							o.hidden.erase(p.name);
						} else {
							o.hidden.insert(p.name);
						}
					}
					ImGui::SameLine();
					const ImVec2 at = ImGui::GetCursorScreenPos();
					const float  sz = ImGui::GetTextLineHeight();
					ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, at.y + 2.0f), ImVec2(at.x + sz, at.y + sz - 2.0f), ColorOf(p.order), 3.0f);
					ImGui::Dummy(ImVec2(sz, sz));
					ImGui::SameLine();
					const char* label = p.name == "(created in game)" ? Tr("(created in game)") : p.name.c_str();
					ImGui::TextUnformatted(std::format("{}  ({})", label, p.count).c_str());
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
		}
		ImGui::EndDisabled();
	}

	void DrawOverlay(float a_viewW, float a_viewH)
	{
		auto& o = Opt();
		if (!o.enabled || a_viewW <= 1.0f || a_viewH <= 1.0f) {
			return;
		}
		RequestCollect();
		auto* cam = RE::Main::WorldRootCamera();
		if (!cam) {
			return;
		}
		const auto& w2c = cam->GetRuntimeData().worldToCam;
		const auto& port = cam->GetRuntimeData2().port;

		std::vector<Item>      items;
		std::vector<PluginRow> plugins;
		{
			auto&            d = Data();
			std::scoped_lock lk(d.lock);
			items = d.items;
			plugins = d.plugins;
		}
		std::vector<bool> show(plugins.size());
		for (std::size_t i = 0; i < plugins.size(); ++i) {
			show[i] = !o.hidden.contains(plugins[i].name);
		}
		constexpr int kEdges[12][2]{ { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 },
			{ 3, 7 } };
		auto* dl = ImGui::GetBackgroundDrawList();
		for (const auto& item : items) {
			if (item.plugin >= plugins.size() || !show[item.plugin]) {
				continue;
			}
			ImVec2 pt[8];
			bool   ok = true;
			for (int c = 0; c < 8 && ok; ++c) {
				float sx = 0.0f, sy = 0.0f, sz = 0.0f;
				ok = RE::NiCamera::WorldPtToScreenPt3(w2c, port, item.corners[c], sx, sy, sz, 1e-5f) && sz > 0.0f;
				pt[c] = ImVec2(sx * a_viewW, (1.0f - sy) * a_viewH);
			}
			if (!ok) {
				continue;
			}
			const float fade = std::clamp(1.0f - item.dist / (o.radius * 1.15f), 0.35f, 1.0f);
			const ImU32 col = ColorOf(plugins[item.plugin].order, 0.9f * fade);
			for (const auto& e : kEdges) {
				dl->AddLine(pt[e[0]], pt[e[1]], col, 1.5f);
			}
			if (o.labels) {
				ImVec2 top = pt[0];
				for (const auto& p : pt) {
					if (p.y < top.y) {
						top = p;
					}
				}
				const auto& name = plugins[item.plugin].name;
				dl->AddText(ImVec2(top.x + 1.0f, top.y - 15.0f), IM_COL32(0, 0, 0, 200), name.c_str());
				dl->AddText(ImVec2(top.x, top.y - 16.0f), col, name.c_str());
			}
		}
	}
}
