#include "API/SpfBridge.h"

#include "Building/PlacementStore.h"
#include "Building/ProjectRules.h"
#include "Core/DataPlace.h"
#include "Utils/FormUtils.h"

// project (the sets as the player sees them) and export (a project as a mod of its own).

namespace Krypton::API::SpfBridge
{
	namespace
	{
		using Building::PlacementStore;
		using Building::SetKind;

		json List()
		{
			return OnMain([]() {
				auto*      store = PlacementStore::GetSingleton();
				const auto pending = store->Pending();
				json       list = json::array();
				for (const auto& s : store->Sets()) {
					list.push_back({ { "name", s.name }, { "build_saves_here", FormUtils::IEquals(s.name, TargetSet()) }, { "objects", s.count }, { "changes", s.edits }, { "rules", s.rules }, { "off", s.off }, { "in_use", s.name == store->Current() },
						{ "mod", s.mod.empty() ? json(nullptr) : json(s.mod) }, { "changed_since_export", s.modStale }, { "lives_in_mod", s.lives }, { "mod_off", s.modOff }, { "plugin_loaded", s.pluginActive },
						{ "plugin_by_save", s.kind == SetKind::Esl } });
				}
				return json{ { "in_use", store->Current().empty() ? json(nullptr) : json(store->Current()) },
					{ "unsaved", { { "added", pending.added }, { "moved", pending.moved }, { "removed", pending.removed }, { "changes", pending.edits }, { "projects", pending.touchedSets } } },
					{ "folder", FormUtils::PathToUtf8(PlacementStore::Folder()) }, { "deleted", store->Deleted() }, { "projects", std::move(list) } };
			});
		}

		std::string Named(const json& a_args, const char* a_key)
		{
			const auto v = Text(a_args, a_key);
			if (!v || v->empty()) {
				Fail("bad_args", std::format("'{}' is missing", a_key));
			}
			return *v;
		}

		std::string Known(const std::string& a_name)
		{
			for (const auto& s : PlacementStore::GetSingleton()->Sets()) {
				if (FormUtils::IEquals(s.name, a_name)) {
					return s.name;
				}
			}
			Fail("no_such", std::format("there is no project '{}'", a_name));
		}

		void Run(std::function<std::string()> a_fn)
		{
			if (const auto err = OnMain([fn = std::move(a_fn)]() { return json(fn()); }).get<std::string>(); !err.empty()) {
				Fail("failed", err);
			}
		}

		json Named(const std::map<std::string, std::string>& a_things)
		{
			json out = json::array();
			for (const auto& [id, label] : a_things) {
				out.push_back({ { "id", id }, { "name", label } });
			}
			return out;
		}

		// New objects in no project that the commands did not place.
		Building::ProjectContent PlayersNew()
		{
			auto c = PlacementStore::GetSingleton()->NotSaved();
			std::erase_if(c.objects, [](const auto& kv) { return Made::Has(Made::Kind::Placed, kv.first); });
			return c;
		}

		json Project(const json& a_args, std::size_t)
		{
			const auto what = Text(a_args, "do").value_or("list");
			auto*      store = PlacementStore::GetSingleton();
			json       note = nullptr;
			json       more = json::object();
			if (what == "new") {
				const auto n = Named(a_args, "name");
				Run([store, n]() { return store->CreateProject(n); });
				UseSet(n);
			} else if (what == "use") {
				const auto n = Known(Named(a_args, "name"));
				Run([store, n]() { return store->SetCurrent(n); });
				UseSet(n);
			} else if (what == "rename") {
				const auto n = Known(Named(a_args, "name")), to = Named(a_args, "to");
				Run([store, n, to]() { return store->RenameProject(n, to); });
				if (FormUtils::IEquals(TargetSet(), n)) {
					UseSet(to);
				}
			} else if (what == "copy") {
				Run([store, n = Known(Named(a_args, "name")), to = Named(a_args, "to")]() {
					auto err = store->CopyProject(n, to);
					if (err.empty()) {
						for (const auto& r : store->Rows()) {
							if (r.data.set == to) {
								Made::Add(Made::Kind::Placed, r.data.id);
							}
						}
					}
					return err;
				});
			} else if (what == "on" || what == "off") {
				Run([store, n = Known(Named(a_args, "name")), off = what == "off"]() { return store->SetProjectOff(n, off); });
				if (auto text = store->SwitchNote(Named(a_args, "name")); !text.empty()) {
					note = std::move(text);
				}
			} else if (what == "take_back") {
				Run([store, n = Known(Named(a_args, "name"))]() { return store->TakeBack(n); });
			} else if (what == "undelete") {
				Run([store, n = Named(a_args, "name")]() { return store->Undelete(n); });
			} else if (what == "move") {
				std::vector<std::string> ids;
				if (const auto it = a_args.find("ids"); it != a_args.end() && it->is_array()) {
					for (const auto& v : *it) {
						if (v.is_string()) {
							ids.push_back(v.get<std::string>());
						}
					}
				}
				if (ids.empty()) {
					Fail("bad_args", "'ids' is a list of object ids; build list has them");
				}
				Run([store, ids, n = Known(Named(a_args, "to"))]() { return store->MoveToProject(ids, n); });
			} else if (what == "save") {
				const auto n = Known(Named(a_args, "name"));
				const bool all = Flag(a_args, "all").value_or(false);
				const auto players = PlayersNew();
				more[all ? "players_objects_taken" : "players_objects_left_unsaved"] = Named(players.objects);
				if (!all && Flag(a_args, "others").value_or(false)) {
					Fail("bad_args", "'others' saves everything unsaved, also the player's: it needs all: true");
				}
				Run([store, n, all, others = Flag(a_args, "others").value_or(false)]() {
					auto kind = SetKind::Json;
					for (const auto& s : store->Sets()) {
						if (s.name == n) kind = s.kind;
					}
					Building::SaveRequest req{ .name = n, .kind = kind, .isNew = false, .others = others };
					if (!all) {
						req.only = Made::All(Made::Kind::Placed);
						req.worldEdits = true;  // those made for this project
					}
					return store->Save(req);
				});
				note = store->LastSaveNote();
			} else if (what == "delete") {
				const auto n = Known(Named(a_args, "name"));
				if (!FormUtils::ToLower(n).starts_with("test_") && !Flag(a_args, "sure").value_or(false)) {
					Fail("not_a_test", "this may be the player's work: only names beginning with \"test_\" go without sure: true");
				}
				const auto keep = PlayersPart(n);
				if (!keep.Empty()) {
					more["players_work"] = { { "objects", Named(keep.objects) }, { "changes", Named(keep.edits) }, { "rules", keep.rules } };
					if (!Flag(a_args, "keep_players").value_or(false)) {
						Fail("players", std::format("the project holds work of the player: {}. keep_players: true deletes the rest and leaves this in the world, in no project; the player can delete it all in the panel",
							more["players_work"].dump()));
					}
					if (!keep.edits.empty() || !keep.rules.empty()) {
						for (const auto& s : store->Sets()) {
							if (s.name == n && s.lives) {
								Fail("players", "the changes and rules of this project live in its mod; take_back first, with the mod off, then they can be kept");
							}
						}
					}
				}
				auto text = std::make_shared<std::string>();
				Run([store, n, text, keep]() { return store->DeleteSet(n, *text, keep); });
				note = *text;
				if (FormUtils::IEquals(TargetSet(), n)) {
					UseSet({});
				}
			} else if (what != "list") {
				Fail("bad_args", "'do' must be one of: list, new, use, rename, copy, on, off, move, take_back, save, delete, undelete");
			}
			auto out = List();
			out["note"] = note;
			out.update(more);
			return out;
		}

		json Export(const json& a_args, std::size_t)
		{
			auto*      store = PlacementStore::GetSingleton();
			const auto what = Text(a_args, "do").value_or("check");
			Building::ExportRequest req;
			req.project = Known(Text(a_args, "project").value_or(store->Current()));
			req.mod = Text(a_args, "mod").value_or("");
			if (req.mod.empty()) {
				for (const auto& s : store->Sets()) {
					if (s.name == req.project) req.mod = s.mod.empty() ? s.name : s.mod;
				}
			}
			req.again = Flag(a_args, "again").value_or(false);
			req.unowned = Flag(a_args, "unowned").value_or(false);
			req.unownedRules = Flag(a_args, "unowned_rules").value_or(false);
			std::string why;
			const auto  target = store->CheckExport(req, why);
			const auto  mods = Core::DataPlace::ModsDir();
			auto        path = (mods.empty() ? std::filesystem::path{ "Data" } : mods / std::filesystem::path{ std::u8string(req.mod.begin(), req.mod.end()) }) / Building::PluginFileOf(req.project);
			json        out{ { "project", req.project }, { "mod", req.mod }, { "plugin", FormUtils::PathToUtf8(path.make_preferred()) },
                { "target", target == PlacementStore::ExportTarget::New ? "new" : target == PlacementStore::ExportTarget::Again ? "again" : "taken" }, { "problem", why.empty() ? json(nullptr) : json(why) } };
			const bool all = Flag(a_args, "all").value_or(false);
			if (req.project == store->Current()) {
				out[all ? "players_objects_taken" : "players_objects_left_unsaved"] = Named(PlayersNew().objects);
			}
			if (!all) {
				req.only = Made::All(Made::Kind::Placed);
			}
			json warnings = json::array();
			if (const auto frozen = store->FrozenEdits(req.project); !frozen.empty()) {
				std::string names;
				for (const auto& f : frozen) names += (names.empty() ? "" : ", ") + f;
				warnings.push_back(std::format("{} object(s) are frozen in place or have no collision; the plugin cannot hold that, it works only with Krypton and this project, without them the object can fall: {}", frozen.size(), names));
			}
			out["warnings"] = std::move(warnings);
			if (what == "check") {
				out["unowned_changes"] = OnMain([store]() { return json(store->UnownedEdits()); });
				out["unowned_rules"] = OnMain([store]() { return json(store->UnownedRules()); });
				return out;
			}
			if (what != "write") {
				Fail("bad_args", "'do' is check or write");
			}
			if (target == PlacementStore::ExportTarget::Again && !req.again) {
				Fail("exists", "the mod holds an earlier export; say again: true to replace it");
			}
			auto note = std::make_shared<std::string>();
			Run([store, req, note]() { return store->Export(req, *note); });
			out["written"] = true;
			out["note"] = *note;
			return out;
		}

		constexpr Command kCommands[] = {
			{ "project", "Projects: which one is in use, new, rename, copy, on / off, move objects, save, delete.",
				R"({"do":"str?","name":"str?","to":"str?","ids":"list?","others":"bool?","all":"bool?","sure":"bool?","keep_players":"bool?"})", &Project },
			{ "export", "A project as a mod of its own: check what would happen, or write it.",
				R"({"do":"str?","project":"str?","mod":"str?","again":"bool?","all":"bool?","unowned":"bool?","unowned_rules":"bool?"})", &Export },
		};
	}

	Building::ProjectContent PlayersPart(const std::string& a_project)
	{
		auto c = PlacementStore::GetSingleton()->ContentOf(a_project);
		std::erase_if(c.rules, [](const std::string& r) { return Made::Has(Made::Kind::Rule, r); });
		std::set<std::string> with;  // objects that carry a rule of the player's
		for (const auto& r : c.rules) {
			if (const auto placed = Building::ProjectRules::PlacedOf(r); !placed.empty()) {
				with.insert(placed);
			}
		}
		std::erase_if(c.objects, [&](const auto& kv) { return Made::Has(Made::Kind::Placed, kv.first) && !with.contains(FormUtils::ToLower(kv.first)); });
		std::erase_if(c.edits, [](const auto& kv) { return Made::Has(Made::Kind::Moved, kv.first) || Made::Has(Made::Kind::Deleted, kv.first); });
		return c;
	}

	std::span<const Command> ProjectCommands() { return kCommands; }
}
