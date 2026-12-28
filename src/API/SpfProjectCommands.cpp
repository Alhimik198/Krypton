#include "API/SpfBridge.h"

#include "Building/PlacementStore.h"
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

		json Project(const json& a_args, std::size_t)
		{
			const auto what = Text(a_args, "do").value_or("list");
			auto*      store = PlacementStore::GetSingleton();
			json       note = nullptr;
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
				Run([store, n, others = Flag(a_args, "others").value_or(false)]() {
					auto kind = SetKind::Json;
					for (const auto& s : store->Sets()) {
						if (s.name == n) kind = s.kind;
					}
					return store->Save({ .name = n, .kind = kind, .isNew = false, .others = others });
				});
				note = store->LastSaveNote();
			} else if (what == "delete") {
				const auto n = Known(Named(a_args, "name"));
				if (!FormUtils::ToLower(n).starts_with("test_") && !Flag(a_args, "sure").value_or(false)) {
					Fail("not_a_test", "this may be the player's work: only names beginning with \"test_\" go without sure: true");
				}
				auto text = std::make_shared<std::string>();
				Run([store, n, text]() { return store->DeleteSet(n, *text); });
				note = *text;
				if (FormUtils::IEquals(TargetSet(), n)) {
					UseSet({});
				}
			} else if (what != "list") {
				Fail("bad_args", "'do' must be one of: list, new, use, rename, copy, on, off, move, take_back, save, delete, undelete");
			}
			auto out = List();
			out["note"] = note;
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
				R"({"do":"str?","name":"str?","to":"str?","ids":"list?","others":"bool?","sure":"bool?"})", &Project },
			{ "export", "A project as a mod of its own: check what would happen, or write it.",
				R"({"do":"str?","project":"str?","mod":"str?","again":"bool?","unowned":"bool?","unowned_rules":"bool?"})", &Export },
		};
	}

	std::span<const Command> ProjectCommands() { return kCommands; }
}
