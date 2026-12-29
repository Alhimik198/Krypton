#include "Preview/PreviewSession.h"
#include "UI/DiagnosticsUI.h"
#include "UI/Localization.h"
#include "UI/PanelRegistry.h"
#include "UI/Theme.h"
#include "UI/ViewModesUI.h"
#include "UI/Widgets.h"
#include "Vision/VisionConfig.h"
#include "Vision/VisionScanner.h"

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
				{ Mode::ObjectInfo, TrN("Objects"),
					TrN("Name, kind, plugin and ID over the objects around you."),
					{} },
				{ Mode::ObjectBounds, TrN("Objects"),
					TrN("The box the game keeps for each object. Occlusion, selection and placement use it."),
					{} },
				{ Mode::SceneGraph, TrN("Objects"),
					TrN("What a model is built from: its nodes and shapes, and which of them are hidden."),
					{ { Theme::kVisionCyan32, TrN("node") }, { Theme::kVisionGreen32, TrN("shape") }, { Theme::kVisionRed32, TrN("hidden") } } },
				{ Mode::Material, TrN("Objects"),
					TrN("Shader, textures and triangle count of the models."),
					{} },
				{ Mode::Physics, TrN("Objects"),
					TrN("The collision shapes the game really uses, with mass, speed and collision layer. Actors also show their body and weapon reach."),
					{ { Theme::kVisionGreen32, TrN("moves") }, { Theme::kVisionMuted32, TrN("fixed") }, { Theme::kVisionAmber32, TrN("other") } } },
				{ Mode::Animation, TrN("Objects"),
					TrN("Animation project and state of actors and moving objects."),
					{} },
				{ Mode::AIPerception, TrN("NPCs"),
					TrN("How far each NPC near you sees and hears right now, worked out from the game's stealth settings, your light, noise and skill."),
					{ { IM_COL32(45, 210, 255, 255), TrN("hearing") }, { IM_COL32(255, 192, 48, 255), TrN("sight") }, { IM_COL32(255, 130, 35, 255), TrN("alerted") },
						{ IM_COL32(255, 68, 56, 255), TrN("sees you") } } },
				{ Mode::NavMesh, TrN("NPCs"),
					TrN("Where NPCs can walk. Objects placed on it get in their way: NPCs walk into them until the navmesh is rebuilt in the Creation Kit."),
					{ { IM_COL32(65, 195, 255, 255), TrN("walkable") }, { Theme::kVisionGreen32, TrN("preferred path") }, { Theme::kVisionAmber32, TrN("door") },
						{ Theme::kVisionOrange32, TrN("overlapping") }, { Theme::kVisionTeal32, TrN("no large creatures") }, { IM_COL32(235, 85, 225, 255), TrN("obstacle") },
						{ Theme::kVisionRed32, TrN("deleted") }, { IM_COL32(255, 255, 255, 255), TrN("where it ends") } },
					false },
				{ Mode::Audio, TrN("World"),
					TrN("Everything around you that makes a constant sound: sound markers, fires, doors, machines. Click a source to select it."),
					{ { IM_COL32(85, 255, 210, 255), TrN("playing now") }, { IM_COL32(235, 130, 255, 255), TrN("sound marker") },
						{ IM_COL32(140, 215, 255, 255), TrN("object with a sound") }, { IM_COL32(150, 150, 160, 255), TrN("silenced by Krypton") }, { IM_COL32(255, 225, 65, 255), TrN("selected") } } },
				{ Mode::Lights, TrN("World"),
					TrN("Light sources with their radius and color, also the ones without a model."),
					{ { Theme::kVisionRed32, TrN("too many shadow lights together") } } },
				{ Mode::TriggersZones, TrN("World"),
					TrN("Invisible trigger boxes, map and idle markers, hazards."),
					{ { Theme::kVisionOrange32, TrN("trigger") } } },
				{ Mode::OcclusionRooms, TrN("World"),
					TrN("Rooms and occlusion planes: what the game stops drawing when you cannot see it."),
					{ { Theme::kVisionBlue32, TrN("room") }, { Theme::kVisionPurple32, TrN("occlusion plane") } } },
				{ Mode::ReferenceLinks, TrN("World"),
					TrN("Arrows from an object to what it depends on."),
					{ { Theme::kVisionAmber32, TrN("enable parent") }, { Theme::kVisionPurple32, TrN("linked reference") }, { Theme::kVisionCyan32, TrN("where a door leads") } } },
				{ Mode::WorldCells, TrN("World"),
					TrN("Borders of the outdoor cells and the cell each object belongs to."),
					{ { Theme::kVisionBlue32, TrN("this cell") }, { Theme::kVisionPurple32, TrN("next to it") } } },
				{ Mode::PluginColors, TrN("Mods"),
					TrN("Objects near you glow in the color of their plugin. Only the look changes, and only while this is on; "
					    "objects that already carry an effect (spells, other mods' shaders) keep it."),
					{} },
				{ Mode::BosSwaps, TrN("Mods"),
					TrN("Objects that Base Object Swapper replaced or moved."),
					{ { IM_COL32(180, 95, 255, 255), TrN("swapped") }, { IM_COL32(75, 225, 195, 255), TrN("moved") } } },
				{ Mode::ScriptsOverrides, TrN("Mods"),
					TrN("Scripts on the objects, quest aliases, locks, and how many plugins change the object."),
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

		// Options only this mode has.
		bool DrawOwnOptions(Mode a_mode, Vision::VisionSettings& a_cfg)
		{
			bool ch = false;
			switch (a_mode) {
			case Mode::ObjectBounds:
				ch |= ImGui::Checkbox(Tr("Axes of the object"), &a_cfg.boundsShowAxes);
				break;
			case Mode::SceneGraph:
				ch |= ImGui::Checkbox(Tr("Hidden parts too"), &a_cfg.sceneGraphShowHidden);
				break;
			case Mode::Physics:
				ch |= ImGui::Checkbox(Tr("Exact shapes"), &a_cfg.physicsShowExactShapes);
				ImGui::SameLine();
				ch |= ImGui::Checkbox(Tr("Boxes where there is no exact shape"), &a_cfg.physicsShowAABB);
				break;
			case Mode::AIPerception:
				ImGui::SetNextItemWidth(200.0f);
				ch |= ImGui::SliderFloat(Tr("NPCs within"), &a_cfg.aiProximityDistance, 250.0f, 3000.0f, "%.0f");
				ImGui::SetNextItemWidth(200.0f);
				ch |= ImGui::SliderInt(Tr("At most NPCs"), &a_cfg.aiMaxNearbyNpcs, 1, 12);
				ch |= ImGui::Checkbox(Tr("Only the selected NPC"), &a_cfg.aiOnlySelectedNpc);
				if (ImGui::BeginTable("##vmAi", 2, ImGuiTableFlags_SizingStretchSame)) {
					const auto box = [&](const char* a_name, bool& a_v) {
						ImGui::TableNextColumn();
						ch |= ImGui::Checkbox(a_name, &a_v);
					};
					box(Tr("Sight"), a_cfg.aiShowCone);
					box(Tr("Sight in full light"), a_cfg.aiShowMaxVision);
					box(Tr("Hearing"), a_cfg.aiShowHearingDisc);
					box(Tr("Usual hearing distance"), a_cfg.aiShowBaselineHearing);
					box(Tr("Hearing as a sphere"), a_cfg.aiShowHearingSphere);
					box(Tr("Flat on the ground"), a_cfg.aiFlatGroundMode);
					box(Tr("What blocks the view of you"), a_cfg.aiShowLosRay);
					box(Tr("Combat target"), a_cfg.aiShowTargetLine);
					box(Tr("Line over the head"), a_cfg.aiShowDetectionBadge);
					ImGui::EndTable();
				}
				break;
			case Mode::Audio:
				ch |= ImGui::Checkbox(Tr("Hearing radius of every source"), &a_cfg.audioShowStaticRadii);
				Widgets::Tooltip(Tr("Off: only the source under the mouse and the selected one show their radius."));
				ch |= ImGui::Checkbox(Tr("Short sounds as they play"), &a_cfg.audioShowDynamicSounds);
				Widgets::Tooltip(Tr("Steps, hits, voices. Turning this on hooks the game's sound object once per session."));
				break;
			case Mode::NavMesh:
				ImGui::SetNextItemWidth(200.0f);
				ch |= ImGui::SliderInt(Tr("At most triangles"), &a_cfg.navMeshMaxTriangles, 100, 6000);
				ch |= ImGui::Checkbox(Tr("Edges"), &a_cfg.navMeshShowBorders);
				ImGui::SameLine();
				ch |= ImGui::Checkbox(Tr("Cover"), &a_cfg.navMeshShowCover);
				ImGui::SameLine();
				ch |= ImGui::Checkbox(Tr("Doors and links"), &a_cfg.navMeshShowPortals);
				break;
			case Mode::Lights:
				ch |= ImGui::Checkbox(Tr("Radius"), &a_cfg.lightsShowRadii);
				ImGui::SameLine();
				ch |= ImGui::Checkbox(Tr("Lights without a model"), &a_cfg.lightsShowInvisibleCores);
				break;
			case Mode::WorldCells:
				ch |= ImGui::Checkbox(Tr("Cell borders"), &a_cfg.worldShowCellGrid);
				break;
			case Mode::ReferenceLinks:
				ch |= ImGui::Checkbox(Tr("Where doors lead"), &a_cfg.linksShowTeleports);
				break;
			default:
				break;
			}
			return ch;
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
			if (a_info.mode != Mode::PluginColors) {
				ImGui::SameLine();
				changed |= ImGui::Checkbox(Tr("Shapes##vm"), &layer.showGeometry);
			}
			changed |= DrawOwnOptions(a_info.mode, a_cfg);
			if (a_info.types) {
				changed |= DrawTypeFilter(layer);
			}
			return changed;
		}

		void DrawProfiles()
		{
			struct Profile
			{
				const char* key;
				const char* name;
			};
			static constexpr Profile kProfiles[] = {
				{ "Overview", TrN("Overview") }, { "Models and materials", TrN("Models and materials") }, { "Collision and physics", TrN("Collision and physics") },
				{ "NPCs and stealth", TrN("NPCs and stealth") }, { "World", TrN("World") }, { "Paths", TrN("Paths") }, { "Light and rooms", TrN("Light and rooms") },
				{ "Mods and scripts", TrN("Mods and scripts") }, { "Sounds only", TrN("Sounds") }
			};
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Ready sets of modes"));
			const float right = ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x;
			bool        first = true;
			for (const auto& p : kProfiles) {
				const char* name = Tr(p.name);
				const float w = ImGui::CalcTextSize(name).x + ImGui::GetStyle().FramePadding.x * 2.0f;
				if (!first && ImGui::GetItemRectMax().x + 6.0f + w < right) {
					ImGui::SameLine(0.0f, 6.0f);
				}
				first = false;
				ImGui::PushID(p.key);
				if (ImGui::SmallButton(name)) {
					Vision::VisionConfig::GetSingleton()->ApplyProfile(p.key);
				}
				ImGui::PopID();
			}
		}

		bool DrawCommon(Vision::VisionSettings& a_cfg)
		{
			bool ch = false;
			if (!ImGui::CollapsingHeader(Tr("Settings of all modes###vmCommon"))) {
				return false;
			}
			ImGui::PushItemWidth(200.0f);
			ch |= ImGui::SliderFloat(Tr("Distance##vmc"), &a_cfg.maxDistance, 300.0f, 10000.0f, "%.0f");
			Widgets::Tooltip(Tr("For modes that have no distance of their own."));
			ch |= ImGui::SliderInt(Tr("At most objects"), &a_cfg.maxObjects, 4, 150);
			Widgets::Tooltip(Tr("The nearest objects are shown. More objects cost more time per frame."));
			ch |= ImGui::SliderFloat(Tr("Fill of shapes"), &a_cfg.fillOpacity, 0.0f, 0.5f, "%.2f");
			const char* detail[] = { Tr("Little"), Tr("Medium"), Tr("Everything") };
			ch |= ImGui::Combo(Tr("Details in the text"), &a_cfg.density, detail, 3);
			ImGui::PopItemWidth();
			ch |= ImGui::Checkbox(Tr("Only what is in view"), &a_cfg.fovOnly);
			ch |= ImGui::Checkbox(Tr("Keep texts apart"), &a_cfg.avoidOverlap);
			ImGui::SameLine();
			ch |= ImGui::Checkbox(Tr("Lines from text to object"), &a_cfg.showLeaderLines);
			ch |= ImGui::Checkbox(Tr("Text in the color of the plugin"), &a_cfg.colorByPlugin);
			ch |= ImGui::Checkbox(Tr("Status in the corner with the panel closed"), &a_cfg.worldShowTelemetryHud);
			return ch;
		}

		void DrawFound(const PanelContext& a_ctx, const Vision::VisionFrameData& a_frame)
		{
			if (a_frame.entries.empty() || !ImGui::CollapsingHeader(std::format("{}###vmFound", TrF("Objects shown: {} of {}", a_frame.entries.size(), a_frame.totalCandidates)).c_str())) {
				return;
			}
			constexpr auto kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
			if (!ImGui::BeginTable("##vmFoundT", 4, kFlags, ImVec2(0.0f, std::min(260.0f, 26.0f * (a_frame.entries.size() + 1.5f))))) {
				return;
			}
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn(Tr("Object"), ImGuiTableColumnFlags_WidthStretch, 1.6f);
			ImGui::TableSetupColumn(Tr("Type"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
			ImGui::TableSetupColumn(Tr("Plugin"), ImGuiTableColumnFlags_WidthStretch, 1.2f);
			ImGui::TableSetupColumn(Tr("Distance"), ImGuiTableColumnFlags_WidthFixed, 80.0f);
			ImGui::TableHeadersRow();
			for (const auto& e : a_frame.entries) {
				ImGui::PushID(static_cast<int>(e.refFormID));
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				if (ImGui::Selectable(e.displayName.c_str(), e.isSelected, ImGuiSelectableFlags_SpanAllColumns)) {
					Diagnostics::SelectReference(a_ctx, e.refFormID);
				}
				ImGui::TableNextColumn();
				ImGui::TextColored(Theme::kMuted, "%s", e.formTypeName.c_str());
				ImGui::TableNextColumn();
				ImGui::TextColored(Theme::kMuted, "%s", e.pluginName.c_str());
				ImGui::TableNextColumn();
				ImGui::Text("%.0f", e.distance);
				ImGui::PopID();
			}
			ImGui::EndTable();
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

			ImGui::SameLine();
			changed |= ImGui::Checkbox(Tr("Radar##vm"), &cfg.showRadar);
			Widgets::Tooltip(Tr("A map of the surroundings in its own window, with search and a walk test: whether an NPC could get there."));
			if (changed) {
				mgr->SetVision(cfg);
				changed = false;
			}
			DrawProfiles();
			cfg = mgr->GetVision();
			const auto frame = Vision::VisionScanner::GetSingleton()->GetSnapshot();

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
						} else if (info.mode == Mode::Audio && cfg.masterEnabled && cfg.modes[idx]) {
							SoundFinder::Draw(a_ctx, *frame);
						}
					}
					ImGui::EndChild();
					ImGui::TreePop();
				}
				ImGui::PopID();
			}
			g_openMode = -1;
			ImGui::Spacing();
			changed |= DrawCommon(cfg);
			if (changed) {
				mgr->SetVision(cfg);
			}
			if (cfg.masterEnabled) {
				DrawFound(a_ctx, *frame);
			}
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
			.order = 810, .place = PanelPlace::Window,
			.badge = [](const PanelContext&) {
				const auto cfg = Vision::VisionConfig::GetSingleton()->GetVision();
				return cfg.masterEnabled ? static_cast<int>(std::ranges::count(cfg.modes, true)) : 0;
			},
			.draw = &Draw });
		reg->AddToolbar({ .id = "view", .align = ToolbarAlign::Left, .order = 260,
			.draw = [](const PanelContext&) {
				auto*      reg = PanelRegistry::GetSingleton();
				const bool on = Vision::VisionConfig::GetSingleton()->GetVision().masterEnabled;
				if (on ? Widgets::PrimaryButton(Tr("View modes##tb")) : ImGui::Button(Tr("View modes##tb"))) {
					if (reg->WindowOpen("ViewTab")) {
						reg->CloseWindow("ViewTab");
					} else {
						reg->Select("ViewTab");
					}
				}
				Widgets::Tooltip(on ? Tr("View modes are on. Click to open or close their window; its first button turns them off.") :
				                      Tr("Ways to look at the world: which plugin an object comes from, where NPCs walk, what makes sounds..."));
			} });
	}
}
