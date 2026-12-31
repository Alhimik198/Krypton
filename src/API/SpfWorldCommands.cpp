#include "API/SpfBridge.h"

#include "Building/BuildCatalog.h"
#include "Building/BuildMode.h"
#include "Building/PlacementStore.h"
#include "Core/DataPlace.h"
#include "Core/MainTask.h"
#include "History/EditHistory.h"
#include "Preview/PreviewSession.h"
#include "UI/OverlayRenderer.h"
#include "UI/ViewModesUI.h"
#include "Utils/FormUtils.h"
#include "Vision/ViewStats.h"
#include "Vision/VisionConfig.h"
#include "Vision/VisionScanner.h"

// view (the view modes and the radar) and build (build mode and its sets).

namespace Krypton::API::SpfBridge
{
	namespace
	{
		using Building::BuildCatalog;
		using Building::BuildMode;
		using Building::PlacementStore;
		using Building::SetKind;
		using Preview::PreviewSession;
		using UI::OverlayRenderer;
		using Vision::VisionConfig;
		using Vision::VisionMode;

		constexpr std::size_t kModes = static_cast<std::size_t>(VisionMode::Count);
		constexpr std::size_t kMaxDetails = 50;

		// ------------------------------------------------------------------ view

		std::optional<VisionMode> ModeByKey(const std::string& a_key)
		{
			for (std::size_t i = 0; i < kModes; ++i) {
				if (FormUtils::IEquals(Vision::VisionModeKey(static_cast<VisionMode>(i)), a_key)) {
					return static_cast<VisionMode>(i);
				}
			}
			return std::nullopt;
		}

		// Whether the scan found what the mode is about on an object it looked at.
		bool Shows(const Vision::VisionObjectEntry& a_e, VisionMode a_mode)
		{
			switch (a_mode) {
			case VisionMode::SceneGraph: return !a_e.sceneNodes.empty();
			case VisionMode::Physics: return a_e.hasPhysics || !a_e.weaponCapsules.empty();
			case VisionMode::Material: return a_e.hasMaterial;
			case VisionMode::AIPerception: return a_e.hasAI;
			case VisionMode::Animation: return a_e.hasAnimation;
			case VisionMode::ObjectBounds: return a_e.hasBounds;
			case VisionMode::ReferenceLinks: return a_e.hasEnableParent || !a_e.linkedRefs.empty() || a_e.hasTeleport;
			case VisionMode::Lights: return a_e.hasLight || a_e.hasEffectRadius;
			case VisionMode::TriggersZones: return a_e.isTriggerOrMarker || a_e.hasEffectRadius;
			case VisionMode::OcclusionRooms: return a_e.hasOcclusion;
			case VisionMode::ScriptsOverrides: return a_e.scriptCount > 0 || a_e.aliasCount > 0 || a_e.overrideCount > 1 || !a_e.lockSummary.empty();
			case VisionMode::BosSwaps: return a_e.hasBosSwap;
			default: return true;
			}
		}

		json Found(VisionMode a_mode, const Vision::VisionFrameData& a_f, bool a_details)
		{
			json list = json::array();
			const auto add = [&](RE::FormID a_ref, const std::string& a_name, const RE::NiPoint3& a_pos, float a_dist, json a_more = json::object()) {
				if (a_details && list.size() < kMaxDetails) {
					a_more["form_id"] = a_ref;
					a_more["name"] = a_name;
					a_more["position"] = Vec(a_pos);
					a_more["distance"] = Num(a_dist);
					list.push_back(std::move(a_more));
				}
			};
			json out = json::object();
			if (a_mode == VisionMode::NavMesh) {
				out["found"] = a_f.navMesh->triangles.size();
				out["navmeshes"] = a_f.navMesh->navMeshCount;
				out["triangles_nearby"] = a_f.navMesh->totalCellTriangles;
				out["cover_edges"] = a_f.navMesh->coverEdges.size();
				out["portal_edges"] = a_f.navMesh->portalEdges.size();
				out["doors"] = a_f.navMesh->doorMarkers.size();
				return out;
			}
			if (a_mode == VisionMode::Audio) {
				out["found"] = a_f.sounds.size();
				out["playing"] = std::ranges::count_if(a_f.sounds, &World::SoundSource::playing);
				out["muted"] = std::ranges::count_if(a_f.sounds, &World::SoundSource::muted);
				for (const auto& s : a_f.sounds) {
					add(s.refID, s.label, s.pos, s.dist, { { "sound", s.sound.descriptorName }, { "radius", Num(s.sound.maxRadius) }, { "playing", s.playing }, { "muted", s.muted } });
				}
			} else if (a_mode == VisionMode::PluginColors) {
				const auto items = UI::PluginHighlight::Found();
				out["found"] = items.size();
				for (const auto& i : items) {
					add(i.ref, i.plugin, i.pos, i.dist);
				}
			} else {
				std::size_t looked = 0, shows = 0;
				for (const auto& e : a_f.entries) {
					if (!(e.matchedModeMask & (1u << std::to_underlying(a_mode)))) {
						continue;
					}
					++looked;
					if (!Shows(e, a_mode)) {
						continue;
					}
					++shows;
					add(e.refFormID, e.displayName, { e.worldPos[0], e.worldPos[1], e.worldPos[2] }, e.distance,
						{ { "type", e.formTypeName }, { "plugin", e.pluginName }, { "lines", e.cardLines } });
				}
				out["found"] = shows;
				out["looked_at"] = looked;
				if (a_mode == VisionMode::WorldCells) {
					out["cells"] = a_f.cellSectors.size();
				}
				if (a_mode == VisionMode::OcclusionRooms || a_mode == VisionMode::TriggersZones) {
					out["volumes"] = std::ranges::count_if(*a_f.volumes, [&](const auto& v) { return (v.kind == 2) == (a_mode == VisionMode::TriggersZones); });
				}
			}
			if (a_details) {
				out["entries"] = std::move(list);
			}
			return out;
		}

		json ViewList(const std::optional<std::string>& a_only, bool a_details, std::size_t a_room)
		{
			auto*      mgr = VisionConfig::GetSingleton();
			const auto cfg = mgr->GetVision();
			const auto frame = Vision::VisionScanner::GetSingleton()->GetSnapshot();
			json       modes = json::array();
			for (std::size_t i = 0; i < kModes; ++i) {
				const auto m = static_cast<VisionMode>(i);
				if (a_only && !FormUtils::IEquals(*a_only, Vision::VisionModeKey(m))) {
					continue;
				}
				json line{ { "mode", Vision::VisionModeKey(m) }, { "title", Vision::VisionModeName(m) }, { "on", mgr->IsModeOn(m) }, { "distance", Num(cfg.EffectiveLayerDistance(m)) } };
				line["last_scan"] = mgr->IsModeOn(m) ? Found(m, *frame, a_details) : json(nullptr);
				modes.push_back(std::move(line));
			}
			if (!a_only || FormUtils::IEquals(*a_only, "radar")) {
				json line{ { "mode", "radar" }, { "title", "Radar" }, { "on", cfg.showRadar }, { "last_scan", nullptr } };
				if (cfg.showRadar) {
					const auto& pois = frame->radarPois;
					json        scan{ { "found", pois.size() }, { "npcs", std::ranges::count_if(pois, &Vision::RadarPoi::isActor) },
                        { "lights", std::ranges::count_if(pois, &Vision::RadarPoi::isLight) }, { "doors", std::ranges::count_if(pois, &Vision::RadarPoi::isDoor) },
                        { "containers", std::ranges::count_if(pois, &Vision::RadarPoi::isContainer) }, { "triangles", frame->navMesh->triangles.size() } };
					if (a_details) {
						auto& list = scan["entries"] = json::array();
						for (const auto& p : pois) {
							if (list.size() < kMaxDetails) {
								list.push_back({ { "form_id", p.refFormID }, { "name", p.displayName }, { "type", p.formTypeName }, { "plugin", p.pluginName },
									{ "position", Vec({ p.worldPos[0], p.worldPos[1], p.worldPos[2] }) }, { "distance", Num(p.distance) } });
							}
						}
					}
					line["last_scan"] = std::move(scan);
				}
				modes.push_back(std::move(line));
			}
			if (a_only && modes.empty()) {
				Fail("no_such", std::format("there is no mode '{}'", *a_only));
			}
			// Too long for one answer: the lists of entries are cut, the counts stay.
			std::size_t keep = kMaxDetails;
			while (a_details && keep > 1 && Dump(modes).size() + 8192 > a_room) {
				keep /= 2;
				for (auto& m : modes) {
					if (m["last_scan"].is_object() && m["last_scan"].contains("entries") && m["last_scan"]["entries"].size() > keep) {
						m["last_scan"]["entries"].erase(m["last_scan"]["entries"].begin() + static_cast<std::ptrdiff_t>(keep), m["last_scan"]["entries"].end());
						m["last_scan"]["cut"] = true;
					}
				}
			}
			return { { "scan", frame->scanSeq }, { "scanned_from", json::array({ Num(frame->playerPos[0]), Num(frame->playerPos[1]), Num(frame->playerPos[2]) }) },
				{ "on", cfg.masterEnabled || cfg.showRadar }, { "with_panel_closed", cfg.showWhenMenuClosed }, { "scripted", mgr->IsScripted() }, { "modes", std::move(modes) },
				{ "settings", VisionConfig::OptionsJson(cfg) }, { "stats", Vision::ViewStats::Json() } };
		}

		json View(const json& a_args, std::size_t a_room)
		{
			const auto what = Text(a_args, "do").value_or("list");
			const auto name = Text(a_args, "mode");
			auto*      mgr = VisionConfig::GetSingleton();
			if (what == "list") {
				return ViewList(name, Flag(a_args, "details").value_or(false), a_room);
			}
			if (what == "off") {
				mgr->EndScripted();
				return ViewList(std::nullopt, false, a_room);
			}
			if (what != "set") {
				Fail("bad_args", "'do' must be one of: list, set, off");
			}
			auto       cfg = mgr->GetVision();
			const auto on = Flag(a_args, "on");
			const auto distance = Number(a_args, "distance", 100.0f, 10000.0f);
			if (name && FormUtils::IEquals(*name, "radar")) {
				cfg.showRadar = on.value_or(true);
			} else if (name) {
				const auto mode = ModeByKey(*name);
				if (!mode) {
					Fail("no_such", std::format("there is no mode '{}'", *name));
				}
				if (!cfg.masterEnabled) {
					cfg.modes.fill(false);  // the modes left over from the player's last use stay off
				}
				const auto i = std::to_underlying(*mode);
				cfg.modes[i] = on.value_or(true);
				cfg.masterEnabled = std::ranges::contains(cfg.modes, true);
				if (distance) {
					cfg.layers[i].maxDistance = *distance;
				}
			} else if (on || distance) {
				Fail("bad_args", "'on' and 'distance' need 'mode'");
			}
			if (const auto s = a_args.find("settings"); s != a_args.end() && !s->is_null()) {
				if (!s->is_object()) {
					Fail("bad_args", "'settings' must be an object");
				}
				for (const auto& [key, value] : s->items()) {
					if (!VisionConfig::SetOption(cfg, key, value)) {
						Fail("bad_args", std::format("'{}' is not a setting, or not with such a value; list shows them all", key));
					}
				}
			}
			const auto before = Vision::VisionScanner::GetSingleton()->GetSnapshot()->scanSeq;
			mgr->SetScripted(cfg);
			// a new picture, so that `list` right after it speaks of these settings
			if (mgr->NeedsScan() && (OverlayRenderer::GetSingleton()->IsVisible() || mgr->IsHudOverlayActive())) {
				const auto end = std::chrono::steady_clock::now() + 3000ms;
				while (Vision::VisionScanner::GetSingleton()->GetSnapshot()->scanSeq < before + 2 && std::chrono::steady_clock::now() < end) {
					std::this_thread::sleep_for(30ms);
				}
			}
			return ViewList(name, false, a_room);
		}

		// ------------------------------------------------------------------ build

		// The set the commands save to. They save only what they made (Made).
		struct Target
		{
			std::string name;
			SetKind     kind{ SetKind::Json };
		};
		std::mutex g_targetLock;
		Target     g_target;

		Target CurrentTarget()
		{
			std::scoped_lock lk(g_targetLock);
			return g_target;
		}

		const char* KindName(SetKind a_kind) { return a_kind == SetKind::Esl ? "esp" : "json"; }

		std::optional<Building::SetInfo> SetByName(const std::string& a_name)
		{
			for (auto& s : PlacementStore::GetSingleton()->Sets()) {
				if (FormUtils::IEquals(s.name, a_name)) {
					return s;
				}
			}
			return std::nullopt;
		}

		json Row(const Building::PlacedRow& a_r)
		{
			const auto& p = a_r.data;
			return { { "id", p.id }, { "label", p.label }, { "base", p.baseSpec }, { "form_id", a_r.refID }, { "set", p.set.empty() ? json(nullptr) : json(p.set) },
				{ "position", Vec(p.pos) }, { "angle", Vec(p.rotDeg) }, { "scale", Num(p.scale) }, { "location", p.IsInterior() ? p.cellSpec : p.worldSpec },
				{ "changed", a_r.changed }, { "off", a_r.off }, { "place", PlacementStore::PlaceName(p) }, { "placed_here", Made::Has(Made::Kind::Placed, p.id) } };
		}

		// Main thread.
		json BuildState()
		{
			auto*      b = BuildMode::GetSingleton();
			const auto p = b->GetParams();
			const auto r = b->GetResult();
			const auto t = CurrentTarget();
			const auto pending = PlacementStore::GetSingleton()->Pending();
			const auto base = b->Base();
			json       out{ { "active", b->IsActive() }, { "base", base ? json{ { "form_id", base }, { "name", BuildCatalog::Label(RE::TESForm::LookupByID(base)) } } : json(nullptr) },
                { "carrying", b->IsMoving() }, { "ruler", b->GetRuler().on },
                { "pose", { { "yaw", Num(p.yawDeg) }, { "pitch", Num(p.pitchDeg) }, { "roll", Num(p.rollDeg) }, { "scale", Num(p.scale) }, { "lift", Num(p.lift) },
                              { "pinned", p.pinned }, { "snap", p.snap }, { "align", p.alignToSurface }, { "snap_objects", p.snapToObjects } } },
                { "set", t.name.empty() ? json(nullptr) : json{ { "name", t.name }, { "format", KindName(t.kind) }, { "saved", SetByName(t.name).has_value() } } },
                { "project", PlacementStore::GetSingleton()->Current().empty() ? json(nullptr) : json(PlacementStore::GetSingleton()->Current()) },
                { "placed_here", std::ranges::count_if(PlacementStore::GetSingleton()->Rows(), [](const auto& r) { return Made::Has(Made::Kind::Placed, r.data.id); }) },
                { "unsaved", { { "added", pending.added }, { "moved", pending.moved }, { "removed", pending.removed }, { "sets", pending.touchedSets } } } };
			if (r.hasPose && b->IsActive()) {  // the last result outlives the mode
				out["ghost"] = { { "position", Vec(r.pos) }, { "angle", Vec(r.rotDeg) }, { "on_surface", r.onSurface }, { "surface", Vec(r.surfacePos) }, { "model", r.hasModel },
					{ "on_navmesh", r.onNavmesh }, { "overlaps", r.overlapRef }, { "snapped_to", r.snapRef } };
			} else {
				out["ghost"] = nullptr;
			}
			out["under_pointer"] = r.hoverRef && b->IsActive() ? json{ { "form_id", r.hoverRef }, { "base", r.hoverBase }, { "placed", r.hoverPlaced } } : json(nullptr);
			return out;
		}

		// The mode only moves on while the panel draws.
		void NeedBuild()
		{
			if (!OverlayRenderer::GetSingleton()->IsVisible()) {
				Fail("window_closed", "build mode works while the panel is open");
			}
			if (!BuildMode::GetSingleton()->IsActive()) {
				Fail("not_building", "build mode is off; start it first");
			}
		}

		// The state once the mode has worked out the object's place anew.
		json AfterFrames()
		{
			for (int i = 0; i < 4; ++i) {
				OnRender([]() { return json(); });
			}
			return OnMain([]() { return BuildState(); });
		}

		RE::TESBoundObject* BaseForm(RE::FormID a_id)
		{
			auto* form = RE::TESForm::LookupByID(a_id);
			auto* base = form ? form->As<RE::TESBoundObject>() : nullptr;
			if (!base || !std::ranges::contains(BuildCatalog::Types(), base->GetFormType())) {
				Fail("no_such", std::format("{:08X} is not an object that can be placed", a_id));
			}
			return base;
		}

		json Place(const json& a_args)
		{
			constexpr float kFar = 1.0e7f;
			const auto x = Number(a_args, "x", -kFar, kFar), y = Number(a_args, "y", -kFar, kFar), z = Number(a_args, "z", -kFar, kFar);
			if (!x || !y || !z) {
				Fail("bad_args", "'x', 'y' and 'z' are needed");
			}
			const RE::NiPoint3 pos{ *x, *y, *z };
			const RE::NiPoint3 rot{ Number(a_args, "pitch", -360.0f, 360.0f).value_or(0.0f), Number(a_args, "roll", -360.0f, 360.0f).value_or(0.0f),
				Number(a_args, "yaw", -360.0f, 360.0f).value_or(0.0f) };
			const auto scale = Number(a_args, "scale", 0.01f, 10.0f).value_or(1.0f);
			auto       id = Form(a_args, "form_id");
			if (id == 0) {
				id = BuildMode::GetSingleton()->Base();
			}
			if (id == 0) {
				Fail("bad_args", "give 'form_id', or take an object with do: \"base\" first");
			}
			return OnMain([=]() {
				NeedGame();
				std::string why;
				auto        p = BuildMode::PlacementHere(BaseForm(id), why);
				if (!p) {
					Fail("cannot_place", why);
				}
				p->pos = pos;
				p->rotDeg = rot;
				p->scale = scale;
				const auto key = PlacementStore::GetSingleton()->Add(std::move(*p));
				Made::Add(Made::Kind::Placed, key);
				for (const auto& r : PlacementStore::GetSingleton()->Rows()) {
					if (r.data.id == key) {
						return Row(r);
					}
				}
				Fail("failed", "the object was not added");
			});
		}

		json Pose(const json& a_args)
		{
			NeedBuild();
			constexpr float kFar = 1.0e7f;
			const auto x = Number(a_args, "x", -kFar, kFar), y = Number(a_args, "y", -kFar, kFar), z = Number(a_args, "z", -kFar, kFar);
			if (x.has_value() != y.has_value() || x.has_value() != z.has_value()) {
				Fail("bad_args", "'x', 'y' and 'z' go together");
			}
			const auto yaw = Number(a_args, "yaw", -360.0f, 360.0f), pitch = Number(a_args, "pitch", -360.0f, 360.0f), roll = Number(a_args, "roll", -360.0f, 360.0f);
			const auto scale = Number(a_args, "scale", 0.01f, 10.0f), lift = Number(a_args, "lift", -5000.0f, 5000.0f);
			const auto snap = Flag(a_args, "snap"), align = Flag(a_args, "align"), objects = Flag(a_args, "snap_objects");
			BuildMode::GetSingleton()->EditParams([&](BuildMode::Params& p) {
				if (x) {  // the point it rests on
					if (!p.pinned) p.liftBefore = p.lift;
					p.pinned = true;
					p.anchor = { *x, *y, *z };
					p.anchorUp = { 0.0f, 0.0f, 1.0f };
					p.anchorOnSurface = true;
					p.offset = {};
				}
				if (yaw) p.yawDeg = *yaw;
				if (pitch) p.pitchDeg = *pitch;
				if (roll) p.rollDeg = *roll;
				if (scale) p.scale = *scale;
				if (lift) p.lift = *lift;
				if (snap) p.snap = *snap;
				if (align) p.alignToSurface = *align;
				if (objects) p.snapToObjects = *objects;
			});
			return AfterFrames();
		}

		json Step(bool a_undo)
		{
			auto*      h = History::EditHistory::GetSingleton();
			const auto label = a_undo ? h->UndoLabel() : h->RedoLabel();
			if (a_undo ? !h->CanUndo() : !h->CanRedo()) {
				Fail("nothing", a_undo ? "there is nothing to undo" : "there is nothing to redo");
			}
			OnMain([a_undo]() -> json {
				a_undo ? PreviewSession::GetSingleton()->UndoEdit() : PreviewSession::GetSingleton()->RedoEdit();
				return {};
			});
			OnMain([]() { return json(); });  // behind the step itself
			return OnMain([label]() {
				return json{ { "step", label }, { "status", PreviewSession::GetSingleton()->GetSnapshot().statusMessage }, { "build", BuildState() } };
			});
		}

		Building::SaveRequest RequestFor(const json& a_args)
		{
			const auto t = CurrentTarget();
			if (t.name.empty()) {
				Fail("no_set", "choose a set first: do: \"new_set\" or \"use_set\"");
			}
			const auto known = SetByName(t.name);
			const auto kind = known ? known->kind : t.kind;
			if (const auto f = Text(a_args, "format"); f && !FormUtils::IEquals(*f, KindName(kind))) {
				Fail("bad_args", std::format("the set '{}' is {}; its format is chosen with new_set", t.name, KindName(kind)));
			}
			auto ours = Made::All(Made::Kind::Moved);
			ours.merge(Made::All(Made::Kind::Deleted));
			return { .name = known ? known->name : t.name, .kind = kind, .isNew = !known, .worldEdits = Flag(a_args, "world_edits").value_or(false), .only = Made::All(Made::Kind::Placed), .onlyEdits = ours };
		}

		json Lines(const std::vector<Building::CheckLine>& a_lines)
		{
			json out = json::array();
			for (const auto& l : a_lines) {
				out.push_back({ { "level", l.level == Building::CheckLine::Level::Bad ? "bad" : l.level == Building::CheckLine::Level::Warn ? "warning" : "info" }, { "text", l.text } });
			}
			return out;
		}

		json Save(const json& a_args)
		{
			const auto req = RequestFor(a_args);
			return OnMain([req]() {
				NeedGame();
				auto*      store = PlacementStore::GetSingleton();
				const auto err = store->Save(req);
				json       warnings = json::array();
				for (const auto note : std::views::split(store->LastSaveNote(), '\n')) {
					if (const std::string s(note.begin(), note.end()); !s.empty()) {
						warnings.push_back(s);
					}
				}
				const auto written = store->LastSaveFiles();
				json       missing = json::array();
				for (const auto& f : req.kind == SetKind::Esl ? std::vector{ Building::PluginFileOf(req.name), req.name + ".json" } : std::vector{ req.name + ".json" }) {
					if (!std::ranges::contains(written, f)) {
						missing.push_back(f);
					}
				}
				const auto pending = store->Pending();
				return json{ { "ok", err.empty() }, { "problem", err.empty() ? json(nullptr) : json(err) }, { "set", req.name }, { "format", KindName(req.kind) }, { "written", written },
					{ "not_written", missing }, { "warnings", warnings }, { "still_unsaved", { { "added", pending.added }, { "moved", pending.moved }, { "removed", pending.removed } } } };
			});
		}

		json Sets()
		{
			const auto t = CurrentTarget();
			json       list = json::array();
			for (const auto& s : PlacementStore::GetSingleton()->Sets()) {
				list.push_back({ { "name", s.name }, { "format", KindName(s.kind) }, { "objects", s.count }, { "changes", s.edits }, { "plugin_loaded", s.pluginActive },
					{ "old_esl_loaded", s.legacyActive }, { "in_use", FormUtils::IEquals(s.name, t.name) } });
			}
			return { { "in_use", t.name.empty() ? json(nullptr) : json(t.name) }, { "sets", std::move(list) } };
		}

		bool IsTestName(const std::string& a_name) { return FormUtils::ToLower(a_name).starts_with("test_"); }

		json Build(const json& a_args, std::size_t a_room)
		{
			const auto what = Text(a_args, "do").value_or("state");
			auto*      mode = BuildMode::GetSingleton();
			auto*      store = PlacementStore::GetSingleton();
			if (what == "state") {
				return OnMain([]() { return BuildState(); });
			}
			if (what == "start" || what == "base") {
				const auto id = Form(a_args, "form_id");
				if (what == "base" && id == 0) {
					Fail("bad_args", "'form_id' is missing");
				}
				if (!OverlayRenderer::GetSingleton()->IsVisible()) {
					Fail("window_closed", "build mode works while the panel is open");
				}
				OnMain([=]() -> json {
					NeedGame();
					if (id != 0) {
						mode->SelectBase(BaseForm(id)->GetFormID());
					} else {
						mode->SetActive(true);
					}
					return {};
				});
				return AfterFrames();
			}
			if (what == "stop") {
				mode->SetActive(false);
				return OnMain([]() { return BuildState(); });
			}
			if (what == "place") {
				return Place(a_args);
			}
			if (what == "place_ghost") {
				NeedBuild();
				const auto before = OnMain([=]() {
					json ids = json::array();
					for (const auto& r : store->Rows()) {
						ids.push_back(r.data.id);
					}
					return ids;
				});
				const bool carrying = mode->IsMoving();
				mode->RequestPlace();
				return OnMain([=]() {
					for (const auto& r : store->Rows()) {
						if (!std::ranges::contains(before, json(r.data.id))) {
							Made::Add(Made::Kind::Placed, r.data.id);
							return Row(r);
						}
					}
					if (carrying) {
						return BuildState();  // a carried object was put down
					}
					Fail("cannot_place", "nothing was placed; state has the ghost, the panel's message says why");
				});
			}
			if (what == "pose") {
				return Pose(a_args);
			}
			if (what == "pin") {
				NeedBuild();
				mode->SetPinned(Flag(a_args, "on").value_or(true));
				return AfterFrames();
			}
			if (what == "undo" || what == "redo") {
				return Step(what == "undo");
			}
			if (what == "list") {
				const auto  set = Text(a_args, "set");
				const auto  offset = static_cast<std::size_t>(Integer(a_args, "offset", 0, 100000).value_or(0));
				const auto  rows = store->Rows();
				json        list = json::array();
				std::size_t at = 0, used = 1024;
				json        next = nullptr;
				for (const auto& r : rows) {
					if ((set && !FormUtils::IEquals(r.data.set, *set)) || at++ < offset) {
						continue;
					}
					auto line = Row(r);
					used += Dump(line).size() + 1;
					if (used > a_room) {
						next = at - 1;
						break;
					}
					list.push_back(std::move(line));
				}
				return { { "total", rows.size() }, { "offset", offset }, { "next_offset", next }, { "objects", std::move(list) } };
			}
			if (what == "remove") {
				const auto id = Text(a_args, "id");
				if (!id) {
					Fail("bad_args", "'id' is missing; list has it");
				}
				if (!Made::Has(Made::Kind::Placed, *id)) {
					Fail("not_ours", "only objects placed by these commands can be removed");
				}
				return OnMain([=]() {
					if (!store->Remove(*id)) {
						Fail("no_such", "the object is gone already");
					}
					return BuildState();
				});
			}
			if (what == "sets") {
				return Sets();
			}
			if (what == "use_set" || what == "new_set" || what == "delete_set") {
				const auto name = Text(a_args, "name").value_or("");
				const auto format = Text(a_args, "format").value_or("json");
				if (format != "json" && format != "esp") {
					Fail("bad_args", "'format' is json or esp");
				}
				const auto known = SetByName(name);
				if (what != "new_set" && !known) {
					Fail("no_such", std::format("there is no set '{}'", name));
				}
				if (what == "delete_set") {
					if (!IsTestName(known->name)) {
						Fail("not_a_test", "only sets whose name begins with \"test_\" can be deleted from here");
					}
					if (const auto players = PlayersPart(known->name); !players.Empty()) {
						Fail("players", std::format("the set holds work of the player ({} object(s), {} change(s), {} rule(s)); project delete with keep_players: true leaves it in the world",
							players.objects.size(), players.edits.size(), players.rules.size()));
					}
					const auto done = OnMain([store, n = known->name]() {
						std::string note;
						const auto  err = store->DeleteSet(n, note);
						return json{ err, note };
					});
					if (const auto err = done[0].get<std::string>(); !err.empty()) {
						Fail("failed", err);
					}
					{
						std::scoped_lock lk(g_targetLock);
						if (FormUtils::IEquals(g_target.name, known->name)) {
							g_target.name.clear();
						}
					}
					auto out = Sets();
					out["note"] = done[1].get<std::string>().empty() ? json(nullptr) : done[1];
					return out;
				} else {
					const auto kind = known ? known->kind : format == "esp" ? SetKind::Esl : SetKind::Json;
					if (what == "new_set") {
						if (const auto why = store->ValidateSetName({ .name = name, .kind = kind, .isNew = true }); !why.empty()) {
							Fail("bad_name", why);
						}
					}
					std::scoped_lock lk(g_targetLock);
					g_target.name = known ? known->name : name;
					g_target.kind = kind;
				}
				return Sets();
			}
			if (what == "check") {
				const auto req = RequestFor(a_args);
				return OnMain([=]() {
					NeedGame();
					auto why = store->ValidateSetName(req);
					return json{ { "set", req.name }, { "format", KindName(req.kind) }, { "new", req.isNew }, { "objects_from_here", req.only->size() },
						{ "problem", why.empty() ? json(nullptr) : json(why) }, { "lines", Lines(store->Check(req)) } };
				});
			}
			if (what == "save") {
				return Save(a_args);
			}
			Fail("bad_args", "'do' must be one of: state, start, stop, base, place, place_ghost, pose, pin, undo, redo, list, remove, sets, use_set, new_set, delete_set, check, save");
		}

		// ------------------------------------------------------------------ data

		json Data(const json& a_args, std::size_t)
		{
			namespace P = Core::DataPlace;
			const auto what = Text(a_args, "do").value_or("state");
			if (what == "move") {
				const auto to = Text(a_args, "to").value_or("");
				if (to != "overwrite" && to != "mod") {
					Fail("bad_args", "'to' is overwrite or mod");
				}
				const auto err = OnMain([to, name = Text(a_args, "name").value_or("Krypton Data")]() {
					return json(P::Move(to == "mod" ? P::Kind::Mod : P::Kind::Overwrite, name));
				}).get<std::string>();
				if (!err.empty()) {
					Fail("failed", err);
				}
			} else if (what != "state") {
				Fail("bad_args", "'do' is state or move");
			}
			const auto i = P::Get();
			json       others = json::array();
			for (const auto& o : i.others) {
				others.push_back(FormUtils::PathToUtf8(o));
			}
			constexpr const char* kStates[] = { "old", "ready", "waiting", "off", "conflict" };
			constexpr const char* kKinds[] = { "data", "overwrite", "mod" };
			return { { "state", kStates[static_cast<int>(i.state)] }, { "kind", kKinds[static_cast<int>(i.kind)] }, { "mod", i.mod }, { "root", FormUtils::PathToUtf8(i.root) },
				{ "folder", FormUtils::PathToUtf8(P::SettingsDir()) }, { "bos_file", FormUtils::PathToUtf8(P::BosFile()) }, { "can_write", P::CanWrite() }, { "can_choose", i.canChoose }, { "others", others } };
		}

		constexpr Command kCommands[] = {
			{ "data", "Where Krypton keeps the player's work, and moving it to Overwrite or a mod of its own.", R"({"do":"str?","to":"str?","name":"str?"})", &Data },
			{ "view", "The view modes and the radar: what is on and what the last scan found, or switch them for a test.",
				R"({"do":"str?","mode":"str?","on":"bool?","distance":"float?","settings":"dict?","details":"bool?"})", &View },
			{ "build", "Build mode: take an object, place and pose it, undo, and save to a set of the tester's own.",
				R"({"do":"str?","form_id":"int|str?","x":"float?","y":"float?","z":"float?","yaw":"float?","pitch":"float?","roll":"float?","scale":"float?","lift":"float?","snap":"bool?","align":"bool?","snap_objects":"bool?","on":"bool?","id":"str?","set":"str?","name":"str?","format":"str?","world_edits":"bool?","offset":"int?"})",
				&Build },
		};
	}

	std::span<const Command> WorldCommands() { return kCommands; }

	std::string TargetSet() { return CurrentTarget().name; }

	void UseSet(const std::string& a_name)
	{
		const auto       known = SetByName(a_name);
		std::scoped_lock lk(g_targetLock);
		g_target = { a_name, known ? known->kind : SetKind::Esl };
	}
}
