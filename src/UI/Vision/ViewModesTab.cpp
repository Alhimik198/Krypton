#include "UI/BuildUI.h"
#include "UI/Localization.h"
#include "UI/PanelRegistry.h"
#include "UI/Theme.h"
#include "UI/ViewModesUI.h"
#include "UI/Widgets.h"
#include "Vision/VisionConfig.h"

// "View modes" section: one switch for all modes, then the modes in groups. The box turns a mode on,
// the row unfolds what it shows (legend), which kinds of objects it covers, its distance and its own
// options. A new mode is one row in Modes() plus its drawing.

namespace Krypton::UI
{
	namespace
	{
		using Mode = Vision::VisionMode;
		using Bit = Vision::ObjectTypeBit;

		struct Legend
		{
			ImU32       color;
			const char* text;
		};

		struct ModeInfo
		{
			Mode                mode;
			const char*         group;  // heading, printed when it changes
			const char*         what;   // one or two sentences
			std::vector<Legend> legend;
			bool                types{ true };  // the filter by kind of object applies
		};

		const std::vector<ModeInfo>& Modes()
		{
			static const std::vector<ModeInfo> s_modes{
				{ Mode::PluginColors, TrN("Mods"),
					TrN("Objects near you glow in the color of their plugin. Only the look changes, and only while this is on; "
					    "objects that already carry an effect (spells, other mods' shaders) keep it."),
					{} },
			};
			return s_modes;
		}

		int g_openMode = -1;  // unfold this mode's row on the next frame (quick link)

		void DrawLegend(const std::vector<Legend>& a_legend)
		{
			const float right = ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x;
			bool        first = true;
			for (const auto& l : a_legend) {
				const char* text = Tr(l.text);
				const float sz = ImGui::GetTextLineHeight();
				const float w = sz + 6.0f + ImGui::CalcTextSize(text).x;
				if (!first && ImGui::GetItemRectMax().x + 14.0f + w < right) {
					ImGui::SameLine(0.0f, 14.0f);
				}
				first = false;
				const ImVec2 p = ImGui::GetCursorScreenPos();
				ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x, p.y + 2.0f), ImVec2(p.x + sz, p.y + sz - 2.0f), l.color | IM_COL32(0, 0, 0, 255), 3.0f);
				ImGui::Dummy(ImVec2(sz, sz));
				ImGui::SameLine(0.0f, 6.0f);
				ImGui::TextColored(Theme::kMuted, "%s", text);
			}
		}

		bool DrawTypeFilter(Vision::VisionLayerConfig& a_layer)
		{
			struct TypeName
			{
				Bit         bit;
				const char* name;
			};
			static constexpr TypeName kTypes[] = {
				{ Bit::Statics, TrN("Statics") }, { Bit::Actors, TrN("NPCs") }, { Bit::Containers, TrN("Containers") }, { Bit::Activators, TrN("Activators") },
				{ Bit::Items, TrN("Items") }, { Bit::Lights, TrN("Lights") }, { Bit::Doors, TrN("Doors") }, { Bit::Other, TrN("Other") }
			};
			bool changed = false;
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Kinds of objects"));
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("All##vmAll"))) {
				a_layer.typeMask = 0xFF;
				changed = true;
			}
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("None##vmNone"))) {
				a_layer.typeMask = 0;
				changed = true;
			}
			if (ImGui::BeginTable("##vmTypes", 4, ImGuiTableFlags_SizingStretchSame)) {
				for (const auto& t : kTypes) {
					ImGui::TableNextColumn();
					const auto bit = static_cast<std::uint8_t>(t.bit);
					bool       on = (a_layer.typeMask & bit) != 0;
					if (ImGui::Checkbox(Tr(t.name), &on)) {
						a_layer.typeMask = static_cast<std::uint8_t>(on ? a_layer.typeMask | bit : a_layer.typeMask & ~bit);
						changed = true;
					}
				}
				ImGui::EndTable();
			}
			return changed;
		}

		// The settings of one mode, inside its unfolded row. True when a_cfg changed.
		bool DrawMode(const ModeInfo& a_info, Vision::VisionSettings& a_cfg)
		{
			bool  changed = false;
			auto& layer = a_cfg.layers[static_cast<std::size_t>(a_info.mode)];
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kMuted, "%s", Tr(a_info.what));
			ImGui::PopTextWrapPos();
			DrawLegend(a_info.legend);

			float dist = a_cfg.EffectiveLayerDistance(a_info.mode);
			ImGui::SetNextItemWidth(200.0f);
			if (ImGui::SliderFloat(Tr("Distance##vm"), &dist, 300.0f, 10000.0f, "%.0f")) {
				layer.maxDistance = dist;
				changed = true;
			}
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Reset##vm"))) {
				a_cfg.ResetLayerConfig(a_info.mode);
				changed = true;
			}
			Widgets::Tooltip(Tr("Puts this mode's distance and filters back to their defaults."));
			const char* labels = a_info.mode == Mode::PluginColors ? Tr("Plugin names over the objects") : Tr("Text over the objects");
			changed |= ImGui::Checkbox(labels, &layer.showLabels);
			if (a_info.types) {
				changed |= DrawTypeFilter(layer);
			}
			return changed;
		}

		void Draw(const PanelContext& a_ctx)
		{
			auto* mgr = Vision::VisionConfig::GetSingleton();
			auto  cfg = mgr->GetVision();
			bool  changed = false;

			if (cfg.masterEnabled ? Widgets::PrimaryButton(Tr("View modes are on##vm")) : ImGui::Button(Tr("View modes are off##vm"))) {
				cfg.masterEnabled = !cfg.masterEnabled;
				changed = true;
			}
			Widgets::Tooltip(Tr("Turns everything below on or off at once; the choice of modes stays."));
			ImGui::SameLine();
			changed |= ImGui::Checkbox(Tr("Also with the panel closed##vm"), &cfg.showWhenMenuClosed);
			Widgets::Tooltip(Tr("Keeps the modes on screen while you walk around with Krypton closed."));

			const char* group = "";
			for (const auto& info : Modes()) {
				const auto idx = static_cast<std::size_t>(info.mode);
				if (std::string_view(group) != info.group) {
					group = info.group;
					Widgets::SectionTitle(Tr(group));
				}
				ImGui::PushID(static_cast<int>(idx));
				bool turnedOn = false;
				if (ImGui::Checkbox("##on", &cfg.modes[idx])) {
					changed = true;
					turnedOn = cfg.modes[idx];
					cfg.masterEnabled |= turnedOn;  // picking a mode means wanting to see it
				}
				ImGui::SameLine();
				if (turnedOn || g_openMode == static_cast<int>(idx)) {
					ImGui::SetNextItemOpen(true);
				}
				const bool dim = !cfg.modes[idx] || !cfg.masterEnabled;
				if (dim) {
					ImGui::PushStyleColor(ImGuiCol_Text, Theme::kMuted);
				}
				const bool open = ImGui::TreeNodeEx("##row", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", Tr(Vision::VisionModeName(info.mode)));
				if (dim) {
					ImGui::PopStyleColor();
				}
				if (open) {
					if (ImGui::BeginChild("##cfg", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
						changed |= DrawMode(info, cfg);
						if (changed) {
							mgr->SetVision(cfg);  // the options below read the current settings
							changed = false;
						}
						if (info.mode == Mode::PluginColors) {
							PluginHighlight::DrawOptions();
							cfg = mgr->GetVision();
						}
					}
					ImGui::EndChild();
					ImGui::TreePop();
				}
				ImGui::PopID();
			}
			g_openMode = -1;
			if (changed) {
				mgr->SetVision(cfg);
			}
			ImGui::Spacing();
			WorldLayers::DrawSection(a_ctx);
		}
	}

	void OpenViewMode(int a_mode)
	{
		g_openMode = a_mode;
		PanelRegistry::GetSingleton()->Select("ViewTab");
	}

	void RegisterViewModePanels()
	{
		auto* reg = PanelRegistry::GetSingleton();
		reg->Add({ .id = "ViewTab", .group = TrN("Location"), .title = TrN("View modes"),
			.tooltip = TrN("Ways to look at the world: which plugin an object comes from, where NPCs walk, what makes sounds..."),
			.order = 810,
			.badge = [](const PanelContext&) {
				const auto cfg = Vision::VisionConfig::GetSingleton()->GetVision();
				return cfg.masterEnabled ? static_cast<int>(std::ranges::count(cfg.modes, true)) : 0;
			},
			.draw = &Draw });
		reg->AddToolbar({ .id = "view", .align = ToolbarAlign::Left, .order = 260,
			.draw = [](const PanelContext&) {
				auto* mgr = Vision::VisionConfig::GetSingleton();
				auto  cfg = mgr->GetVision();
				if (cfg.masterEnabled ? Widgets::PrimaryButton(Tr("View modes##tb")) : ImGui::Button(Tr("View modes##tb"))) {
					if (cfg.masterEnabled) {
						cfg.masterEnabled = false;
						mgr->SetVision(cfg);
					} else {
						PanelRegistry::GetSingleton()->Select("ViewTab");
					}
				}
				Widgets::Tooltip(cfg.masterEnabled ? Tr("View modes are on. Click to turn them all off.") :
				                                     Tr("Ways to look at the world: which plugin an object comes from, where NPCs walk, what makes sounds..."));
			} });
	}
}
