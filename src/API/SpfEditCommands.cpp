#include "API/SpfBridge.h"

#include "Building/PlacementStore.h"
#include "Building/ProjectRules.h"
#include "Core/SaveGuard.h"
#include "Override/OverrideGenerator.h"
#include "Preview/PreviewSession.h"
#include "Runtime/ModelSwapEngine.h"
#include "Utils/FormUtils.h"

// edit (changes of existing objects), rule (light, VFX, material, shader, sound, model) and log. Everything goes
// through PreviewSession, as in the panel. A rule or a change the player saved is never replaced or removed.

namespace Krypton::API::SpfBridge
{
	namespace
	{
		using Building::PlacementStore;
		using Preview::PreviewSession;
		using Preview::SessionSnapshot;
		using Runtime::EffectScope;

		PreviewSession* Session() { return PreviewSession::GetSingleton(); }

		std::string SpecOf(RE::FormID a_ref) { return Runtime::NormalizeSpecKey(FormUtils::FormatBosFormSpec(a_ref)); }

		std::string Status()
		{
			return OnMain([]() { return json(Session()->GetSnapshot().statusMessage); }).get<std::string>();
		}

		RE::FormID NeedForm(const json& a_args)
		{
			const auto id = Form(a_args, "form_id");
			if (id == 0) {
				Fail("bad_args", "'form_id' is missing");
			}
			return id;
		}

		// ------------------------------------------------------------------ edit

		auto* Transforms() { return Runtime::TransformOverrideEngine::GetSingleton(); }

		bool DeletedByRule(const std::string& a_spec)
		{
			for (const auto& r : Override::OverrideGenerator::ListSavedRules()) {
				if (r.isDeleteTransform && Runtime::NormalizeSpecKey(r.lhsSpec) == a_spec) {
					return true;
				}
			}
			return false;
		}

		// Main thread: how the object stands and what Krypton holds about it.
		json EditState(RE::FormID a_id)
		{
			const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id);
			if (!ref) {
				Fail("no_such", std::format("{:08X} is not an object in the world", a_id));
			}
			const auto spec = SpecOf(a_id);
			const auto a = ref->GetAngle();
			const auto s = Session()->GetSnapshot();
			const auto saved = spec.empty() ? std::nullopt : Transforms()->FindPersistentRecord(spec);
			const auto placed = PlacementStore::GetSingleton()->FindByRef(a_id);
			json       out{ { "form_id", a_id }, { "spec", spec }, { "position", Vec(ref->GetPosition()) }, { "angle", Vec({ RE::rad_to_deg(a.x), RE::rad_to_deg(a.y), RE::rad_to_deg(a.z) }) },
                { "scale", Num(ref->GetScale()) }, { "disabled", ref->IsDisabled() }, { "deleted", Core::SaveGuard::IsDeletedThisSession(a_id) || DeletedByRule(spec) },
                { "unsaved", s.active && s.report.refFormID == a_id && s.transDirty }, { "saved", nullptr }, { "project", PlacementStore::GetSingleton()->EditOwner(spec) }, { "placed", placed ? json(*placed) : json(nullptr) },
                { "made_here", { { "moved", Made::Has(Made::Kind::Moved, spec) }, { "deleted", Made::Has(Made::Kind::Deleted, spec) },
                                   { "placed", placed && Made::Has(Made::Kind::Placed, *placed) } } } };
			if (saved) {
				out["saved"] = { { "position", Vec({ saved->posX, saved->posY, saved->posZ }) }, { "angle", Vec({ saved->rotX, saved->rotY, saved->rotZ }) },
					{ "scale", Num(saved->scale) }, { "static_lock", saved->staticLock }, { "no_collision", saved->disableCollision } };
			}
			return out;
		}

		// Refuses what would change something of the player's.
		void NeedOurs(RE::FormID a_id)
		{
			OnMain([a_id]() -> json {
				const auto spec = SpecOf(a_id);
				if (const auto placed = PlacementStore::GetSingleton()->FindByRef(a_id); placed) {
					if (!Made::Has(Made::Kind::Placed, *placed)) {
						Fail("players", "the player placed this object");
					}
					return {};
				}
				if (spec.empty()) {
					Fail("not_available", "the object was created during the game");
				}
				if (Transforms()->FindPersistentRecord(spec) && !Made::Has(Made::Kind::Moved, spec)) {
					Fail("players", "the player has a saved position for this object");
				}
				if (!Made::Has(Made::Kind::Deleted, spec)) {
					for (const auto& r : Override::OverrideGenerator::ListSavedRules()) {  // deleting writes this line of the BOS ini
						if (FormUtils::IEquals(r.section, "[Transforms]") && Runtime::NormalizeSpecKey(r.lhsSpec) == spec) {
							Fail("players", r.isDeleteTransform ? "the player deleted this object" : "the player's BOS file moves this object");
						}
					}
				}
				return {};
			});
		}

		// `project`: the change made while this lives belongs to that project, not to the player's one in use.
		struct ForProject
		{
			ForProject(const json& a_args, RE::FormID a_id)
			{
				const auto wanted = Text(a_args, "project");
				if (!wanted) {
					return;
				}
				spec = OnMain([a_id, name = *wanted]() {
					auto* store = PlacementStore::GetSingleton();
					for (const auto& s : store->Sets()) {
						if (FormUtils::IEquals(s.name, name)) {
							if (s.off || s.modOff) {
								Fail("not_available", std::format("the project '{}' is switched off", s.name));
							}
							const auto of = SpecOf(a_id);
							if (const auto owner = store->EditOwner(of); !owner.empty() && owner != s.name) {
								Fail("other_project", std::format("the change of this object belongs to the project '{}': leave 'project' out to change it there, or restore it first", owner));
							}
							store->ClaimFor(of, s.name);
							return json(of);
						}
					}
					Fail("no_such", std::format("there is no project '{}'; project new makes one", name));
				}).get<std::string>();
			}
			~ForProject()
			{
				if (!spec.empty()) {
					PlacementStore::GetSingleton()->ClaimFor(spec, {});
				}
			}
			ForProject(const ForProject&) = delete;
			ForProject& operator=(const ForProject&) = delete;

			std::string spec;
		};

		json Edit(const json& a_args, std::size_t)
		{
			const auto what = Text(a_args, "do").value_or("state");
			if (what == "list") {
				return OnMain([]() {
					json moved = json::array(), deleted = json::array();
					for (const auto& r : Transforms()->GetAllRecords()) {
						const auto spec = Runtime::NormalizeSpecKey(r.refSpec);
						moved.push_back({ { "form_id", r.refFormID }, { "spec", spec }, { "name", r.displayName }, { "position", Vec({ r.posX, r.posY, r.posZ }) }, { "made_here", Made::Has(Made::Kind::Moved, spec) } });
					}
					for (const auto& r : Override::OverrideGenerator::ListSavedRules()) {
						if (r.isDeleteTransform) {
							const auto spec = Runtime::NormalizeSpecKey(r.lhsSpec);
							deleted.push_back({ { "form_id", FormUtils::ResolveFormSpec(r.lhsSpec) }, { "spec", spec }, { "made_here", Made::Has(Made::Kind::Deleted, spec) } });
						}
					}
					return json{ { "moved", std::move(moved) }, { "deleted", std::move(deleted) } };
				});
			}
			const auto id = NeedForm(a_args);
			const auto state = [id]() { return OnMain([id]() { return EditState(id); }); };
			if (what == "state") {
				return state();
			}
			if (what == "move" || what == "rotate" || what == "scale") {
				constexpr float kFar = 1.0e7f;
				const auto x = Number(a_args, "x", -kFar, kFar), y = Number(a_args, "y", -kFar, kFar), z = Number(a_args, "z", -kFar, kFar);
				const auto pitch = Number(a_args, "pitch", -360.0f, 360.0f), roll = Number(a_args, "roll", -360.0f, 360.0f), yaw = Number(a_args, "yaw", -360.0f, 360.0f);
				const auto scale = Number(a_args, "scale", 0.01f, 10.0f);
				const auto lock = Flag(a_args, "static_lock"), ghost = Flag(a_args, "no_collision");
				if (!x && !y && !z && !pitch && !roll && !yaw && !scale && !lock && !ghost) {
					Fail("bad_args", "nothing to change: x, y, z, pitch, roll, yaw, scale, static_lock, no_collision");
				}
				NeedOurs(id);
				SelectObject(id, a_args);
				OnMain([=]() -> json {
					auto        r = Session()->GetSnapshot().activeTransform;
					const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
					const auto  p = ref->GetPosition();
					const auto  a = ref->GetAngle();
					r.posX = x.value_or(p.x);
					r.posY = y.value_or(p.y);
					r.posZ = z.value_or(p.z);
					r.rotX = pitch.value_or(RE::rad_to_deg(a.x));
					r.rotY = roll.value_or(RE::rad_to_deg(a.y));
					r.rotZ = yaw.value_or(RE::rad_to_deg(a.z));
					r.scale = scale.value_or(ref->GetScale());
					r.staticLock = lock.value_or(r.staticLock);
					r.disableCollision = ghost.value_or(r.disableCollision);
					r.hasTransform = true;
					r.enabled = true;
					Session()->PreviewTransform(r);
					Session()->NoteOuterEdit();
					return {};
				});
				Settle();
				return state();
			}
			if (what == "save") {
				NeedOurs(id);
				const ForProject to(a_args, id);
				const auto spec = OnMain([id]() {
					const auto s = Session()->GetSnapshot();
					if (!s.active || s.report.refFormID != id || !s.transDirty) {
						Fail("nothing", "the object has no unsaved position");
					}
					return json(SpecOf(id));
				}).get<std::string>();
				OnMain([]() -> json {
					Session()->SaveActiveTransform();
					return {};
				});
				if (!WaitFor(5000ms, &OnMain, []() { return !Session()->GetSnapshot().transDirty; })) {
					Fail("not_saved", Status());
				}
				if (OnMain([spec]() { return json(Transforms()->FindPersistentRecord(spec).has_value()); }).get<bool>()) {
					Made::Add(Made::Kind::Moved, spec);
				}
				return state();
			}
			if (what == "revert") {
				OnMain([id]() -> json {
					const auto s = Session()->GetSnapshot();
					if (!s.active || s.report.refFormID != id || !s.transDirty) {
						Fail("nothing", "the object has no unsaved position");
					}
					Session()->RevertActiveTransform();
					return {};
				});
				Settle();
				return state();
			}
			if (what == "delete") {
				NeedOurs(id);
				SelectObject(id, a_args);
				const ForProject to(a_args, id);
				const auto spec = OnMain([id]() { return json(SpecOf(id)); }).get<std::string>();
				const auto placed = OnMain([id]() {
					const auto p = PlacementStore::GetSingleton()->FindByRef(id);
					return json(p.value_or(std::string{}));
				}).get<std::string>();
				OnMain([]() -> json {
					Session()->DeleteTarget();
					return {};
				});
				const bool done = WaitFor(5000ms, &OnMain, [=]() {
					return placed.empty() ? Core::SaveGuard::IsDeletedThisSession(id) : !PlacementStore::GetSingleton()->Get(placed);
				});
				if (!done) {
					Fail("failed", Status());
				}
				if (!placed.empty()) {
					Made::Drop(Made::Kind::Placed, placed);
					return { { "form_id", id }, { "removed", placed } };
				}
				Made::Add(Made::Kind::Deleted, spec);
				return state();
			}
			if (what == "restore") {
				const auto spec = OnMain([id]() { return json(SpecOf(id)); }).get<std::string>();
				const bool deleted = Made::Has(Made::Kind::Deleted, spec), moved = Made::Has(Made::Kind::Moved, spec);
				if (!deleted && !moved) {
					Fail("not_ours", "the commands saved no change of this object");
				}
				OnMain([=]() -> json {
					if (deleted) {
						Session()->RevertSavedBosRule("[Transforms]", FormUtils::FormatBosFormSpec(id), true);
					}
					if (moved) {
						Session()->RevertSavedTransformRule(spec);
					}
					return {};
				});
				Settle();
				const auto left = OnMain([=]() { return json{ DeletedByRule(spec), Transforms()->FindPersistentRecord(spec).has_value() }; });
				if (deleted && !left[0].get<bool>()) Made::Drop(Made::Kind::Deleted, spec);
				if (moved && !left[1].get<bool>()) Made::Drop(Made::Kind::Moved, spec);
				if ((deleted && left[0].get<bool>()) || (moved && left[1].get<bool>())) {
					Fail("failed", Status());
				}
				if (OnMain([=]() { return json(RE::TESForm::LookupByID<RE::TESObjectREFR>(id) == nullptr); }).get<bool>()) {
					return { { "form_id", id }, { "spec", spec }, { "restored", true }, { "loaded", false } };
				}
				return state();
			}
			Fail("bad_args", "'do' must be one of: state, list, move, rotate, scale, save, revert, delete, restore");
		}

		// ------------------------------------------------------------------ rule

		// The five kinds that are lists of items: what differs between them.
		struct LightKind
		{
			using Engine = Runtime::EnbLightEngine;
			using Rule = Runtime::EnbLightRecord;
			static auto& Items(auto& r) { return r.emitters; }
			static auto& Active(const SessionSnapshot& s) { return s.activeLight; }
			static bool  Dirty(const SessionSnapshot& s) { return s.lightDirty; }
			static void  Preview(const Rule& r) { Session()->PreviewLight(r); }
			static void  Save() { Session()->SaveActiveLight(); }
			static void  Revert() { Session()->RevertActiveLight(); }
			static void  Remove(EffectScope a_s, const std::string& a_k) { Session()->RevertSavedLightRule(a_s, a_k); }
		};
		struct VfxKind
		{
			using Engine = Runtime::VfxAttachEngine;
			using Rule = Runtime::VfxRule;
			static auto& Items(auto& r) { return r.attachments; }
			static auto& Active(const SessionSnapshot& s) { return s.activeVfx; }
			static bool  Dirty(const SessionSnapshot& s) { return s.vfxDirty; }
			static void  Preview(const Rule& r) { Session()->PreviewVfx(r); }
			static void  Save() { Session()->SaveActiveVfx(); }
			static void  Revert() { Session()->RevertActiveVfx(); }
			static void  Remove(EffectScope a_s, const std::string& a_k) { Session()->RevertSavedVfxRule(a_s, a_k); }
		};
		struct MaterialKind
		{
			using Engine = Runtime::MaterialOverrideEngine;
			using Rule = Runtime::MaterialRule;
			static auto& Items(auto& r) { return r.parts; }
			static auto& Active(const SessionSnapshot& s) { return s.activeMaterial; }
			static bool  Dirty(const SessionSnapshot& s) { return s.matDirty; }
			static void  Preview(const Rule& r) { Session()->PreviewMaterial(r); }
			static void  Save() { Session()->SaveActiveMaterial(); }
			static void  Revert() { Session()->RevertActiveMaterial(); }
			static void  Remove(EffectScope a_s, const std::string& a_k) { Session()->RevertSavedMaterialRule(a_s, a_k); }
		};
		struct ShaderKind
		{
			using Engine = Runtime::EffectShaderEngine;
			using Rule = Runtime::EffectShaderRule;
			static auto& Items(auto& r) { return r.shaders; }
			static auto& Active(const SessionSnapshot& s) { return s.activeShaders; }
			static bool  Dirty(const SessionSnapshot& s) { return s.shaderDirty; }
			static void  Preview(const Rule& r) { Session()->PreviewShaders(r); }
			static void  Save() { Session()->SaveActiveShaders(); }
			static void  Revert() { Session()->RevertActiveShaders(); }
			static void  Remove(EffectScope a_s, const std::string& a_k) { Session()->RevertSavedShaderRule(a_s, a_k); }
		};
		struct SoundKind
		{
			using Engine = Runtime::SoundAttachEngine;
			using Rule = Runtime::SoundRule;
			static auto& Items(auto& r) { return r.sounds; }
			static auto& Active(const SessionSnapshot& s) { return s.activeSounds; }
			static bool  Dirty(const SessionSnapshot& s) { return s.soundDirty; }
			static void  Preview(const Rule& r) { Session()->PreviewSounds(r); }
			static void  Save() { Session()->SaveActiveSounds(); }
			static void  Revert() { Session()->RevertActiveSounds(); }
			static void  Remove(EffectScope a_s, const std::string& a_k) { Session()->RevertSavedSoundRule(a_s, a_k); }
		};

		const char* ScopeWord(EffectScope a_s) { return a_s == EffectScope::Reference ? "ref" : a_s == EffectScope::BaseForm ? "base" : "model"; }

		EffectScope ScopeArg(const json& a_args)
		{
			const auto s = Text(a_args, "scope").value_or("ref");
			if (s == "ref") return EffectScope::Reference;
			if (s == "base") return EffectScope::BaseForm;
			if (s == "model") return EffectScope::ModelPath;
			Fail("bad_args", "'scope' is ref, base or model");
		}

		std::string NormKey(EffectScope a_s, const std::string& a_key)
		{
			return a_s == EffectScope::ModelPath ? Runtime::NormalizeModelKey(a_key) : Runtime::NormalizeSpecKey(a_key);
		}

		std::string MadeKey(const std::string& a_kind, EffectScope a_s, const std::string& a_key)
		{
			return std::format("{}|{}|{}", a_kind, ScopeWord(a_s), NormKey(a_s, a_key));
		}

		template <class K>
		json RuleJson(const std::string& a_kind, const typename K::Rule& a_r)
		{
			json items = json::array();
			for (const auto& i : K::Items(a_r)) {
				items.push_back(K::Engine::ItemToJson(i));
			}
			json out{ { "kind", a_kind }, { "scope", ScopeWord(a_r.scope) }, { "key", a_r.key }, { "name", a_r.displayName }, { "enabled", a_r.enabled }, { "items", std::move(items) } };
			if constexpr (std::is_same_v<K, SoundKind>) {
				out["mute_original"] = a_r.muteOriginal;
			}
			return out;
		}

		template <class K>
		json RuleState(const std::string& a_kind)
		{
			return OnMain([a_kind]() {
				const auto  s = Session()->GetSnapshot();
				const auto& r = K::Active(s);
				const auto  saved = K::Engine::GetSingleton()->FindPersistentRecord(r.scope, r.key);
				json lights = nullptr;  // what hangs on the object now, whatever the rule says
				if (a_kind == "light") {
					lights = json::array();
					for (const auto& [pos, hidden] : Runtime::EnbLightEngine::GetSingleton()->Attached(RE::TESForm::LookupByID<RE::TESObjectREFR>(s.report.refFormID))) {
						lights.push_back({ { "position", Vec(pos) }, { "hidden", hidden } });
					}
				}
				return json{ { "form_id", s.report.refFormID }, { "attached", std::move(lights) }, { "from_mod", saved ? std::string{} : Building::ProjectRules::FromMod(MadeKey(a_kind, r.scope, r.key)) },
					{ "unsaved", K::Dirty(s) }, { "rule", RuleJson<K>(a_kind, r) }, { "saved", saved ? RuleJson<K>(a_kind, *saved) : json(nullptr) },
					{ "made_here", saved && Made::Has(Made::Kind::Rule, MadeKey(a_kind, r.scope, r.key)) }, { "status", s.statusMessage } };
			});
		}

		template <class K>
		json RuleOf(const std::string& a_kind, const std::string& a_do, const json& a_args)
		{
			if (a_do == "list") {
				return OnMain([a_kind]() {
					json list = json::array();
					for (const auto& r : K::Engine::GetSingleton()->GetAllRecords()) {
						auto line = RuleJson<K>(a_kind, r);
						line["made_here"] = Made::Has(Made::Kind::Rule, MadeKey(a_kind, r.scope, r.key));
						line["project"] = PlacementStore::GetSingleton()->RuleOwner(MadeKey(a_kind, r.scope, r.key));
						list.push_back(std::move(line));
					}
					return json{ { "rules", std::move(list) }, { "from_mods", Building::ProjectRules::ModCount(a_kind) } };
				});
			}
			if (a_do == "remove") {
				const auto  scope = ScopeArg(a_args);
				auto        key = Text(a_args, "key").value_or("");
				if (key.empty()) {
					const auto id = NeedForm(a_args);
					key = OnMain([=]() {
						// The game drops an object from memory with its cell; its key is in the number.
						const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
						return json(ref ? Runtime::ResolveKeyForRef(scope, ref) : scope == EffectScope::Reference ? SpecOf(id) : std::string{});
					}).get<std::string>();
					if (key.empty()) {
						Fail("no_such", std::format("{:08X} is not in memory now: pass the 'key' that list gives", id));
					}
				}
				const auto mine = MadeKey(a_kind, scope, key);
				if (!Made::Has(Made::Kind::Rule, mine)) {
					Fail("not_ours", std::format("the commands saved no such rule: {}", mine));
				}
				OnMain([=]() -> json {
					K::Remove(scope, key);
					return {};
				});
				Settle();
				if (OnMain([=]() { return json(K::Engine::GetSingleton()->FindPersistentRecord(scope, NormKey(scope, key)).has_value()); }).get<bool>()) {
					Fail("failed", Status());
				}
				Made::Drop(Made::Kind::Rule, mine);
				return { { "removed", mine }, { "status", Status() } };
			}

			const auto id = NeedForm(a_args);
			SelectObject(id, a_args);
			if (a_do == "preview") {
				const auto scope = ScopeArg(a_args);
				const auto params = a_args.contains("params") && a_args["params"].is_object() ? a_args["params"] : json::object();
				if (!params.contains("items") && !params.contains("mute_original")) {
					Fail("bad_args", "'params' is {\"items\": [...]}, each as `list` or the rule file has it; sound also takes \"mute_original\"");
				}
				OnMain([=]() -> json {
					auto r = K::Active(Session()->GetSnapshot());
					r.scope = scope;
					r.enabled = true;
					if (const auto it = params.find("items"); it != params.end()) {
						if (!it->is_array()) {
							Fail("bad_args", "'items' must be a list");
						}
						K::Items(r).clear();
						for (const auto& i : *it) {
							if (!i.is_object()) {
								Fail("bad_args", "every item is an object");
							}
							try {
								K::Items(r).push_back(K::Engine::ItemFromJson(i));
							} catch (const std::exception& e) {
								Fail("bad_args", e.what());
							}
						}
					}
					if constexpr (std::is_same_v<K, SoundKind>) {
						r.muteOriginal = Flag(params, "mute_original").value_or(r.muteOriginal);
					}
					K::Preview(r);
					Session()->NoteOuterEdit();
					return {};
				});
				Settle();
				return RuleState<K>(a_kind);
			}
			if (a_do == "state") {
				return RuleState<K>(a_kind);
			}
			if (a_do == "revert") {
				OnMain([]() -> json {
					K::Revert();
					return {};
				});
				Settle();
				return RuleState<K>(a_kind);
			}
			if (a_do == "save") {
				const auto mine = OnMain([=]() {
					const auto  s = Session()->GetSnapshot();
					const auto& r = K::Active(s);
					if (!K::Dirty(s)) {
						Fail("nothing", "the object has no unsaved rule of this kind; preview one first");
					}
					const auto key = MadeKey(a_kind, r.scope, r.key);
					if (K::Engine::GetSingleton()->FindPersistentRecord(r.scope, NormKey(r.scope, r.key)) && !Made::Has(Made::Kind::Rule, key)) {
						Fail("players", "the player has a saved rule here; revert the preview or take another object");
					}
					K::Save();
					return json(key);
				}).get<std::string>();
				if (!WaitFor(5000ms, &OnMain, []() { return !K::Dirty(Session()->GetSnapshot()); })) {
					Fail("not_saved", Status());
				}
				Made::Add(Made::Kind::Rule, mine);
				return RuleState<K>(a_kind);
			}
			Fail("bad_args", "'do' must be one of: list, state, preview, save, revert, remove");
		}

		// ---- the model another mod brings ----

		json ModelState()
		{
			return OnMain([]() {
				const auto s = Session()->GetSnapshot();
				json       variants = json::array();
				for (std::size_t i = 0; i < s.meshVariants.size(); ++i) {
					const auto& v = s.meshVariants[i];
					variants.push_back({ { "index", i }, { "mod", v.modName }, { "archive", v.isFromBsa ? json(v.bsaName) : json(nullptr) }, { "in_game", v.isWinner } });
				}
				return json{ { "form_id", s.report.refFormID }, { "unsaved", s.meshDirty }, { "index", s.meshIndex }, { "model", s.activeModel }, { "variants", std::move(variants) },
					{ "status", s.statusMessage }, { "model_status", s.meshStatus } };
			});
		}

		std::string ModelKey(RE::FormID a_form, bool a_byRef) { return std::format("model|{}|{}", a_byRef ? "ref" : "base", SpecOf(a_form)); }

		bool HasModelRule(RE::FormID a_form, bool a_byRef)
		{
			return std::ranges::any_of(Runtime::ModelSwapEngine::GetSingleton()->GetPersistentRecords(),
				[&](const Runtime::MeshOverrideRecord& r) { return r.formID == a_form && r.byReference == a_byRef; });
		}

		json ModelRule(const std::string& a_do, const json& a_args)
		{
			if (a_do == "list") {
				return OnMain([]() {
					json list = json::array();
					for (const auto& r : Runtime::ModelSwapEngine::GetSingleton()->GetPersistentRecords()) {
						list.push_back({ { "kind", "model" }, { "scope", r.byReference ? "ref" : "base" }, { "key", r.spec }, { "form_id", r.formID }, { "from", r.originalModel }, { "to", r.targetModel },
							{ "mod", r.sourceMod }, { "project", PlacementStore::GetSingleton()->RuleOwner(std::format("model|{}|{}", r.byReference ? "ref" : "base", Runtime::NormalizeSpecKey(r.spec))) }, { "made_here", Made::Has(Made::Kind::Rule, ModelKey(r.formID, r.byReference)) } });
					}
					return json{ { "rules", std::move(list) }, { "from_mods", Building::ProjectRules::ModCount("model") } };
				});
			}
			const auto scope = ScopeArg(a_args);
			if (scope == EffectScope::ModelPath) {
				Fail("bad_args", "a model rule has the scope ref or base");
			}
			const bool byRef = scope == EffectScope::Reference;
			const auto id = NeedForm(a_args);
			const auto form = OnMain([=]() {
				const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
				if (!ref && !(byRef && a_do == "remove")) {
					Fail("no_such", std::format("{:08X} is not an object in the world", id));
				}
				return json(byRef || !ref->GetBaseObject() ? id : ref->GetBaseObject()->GetFormID());
			}).get<RE::FormID>();
			const auto mine = OnMain([=]() { return json(ModelKey(form, byRef)); }).get<std::string>();
			if (a_do == "remove") {
				if (!Made::Has(Made::Kind::Rule, mine)) {
					Fail("not_ours", std::format("the commands saved no such rule: {}", mine));
				}
				OnMain([=]() -> json {
					Session()->RevertSavedMeshRule(form, byRef);
					return {};
				});
				Settle();
				if (OnMain([=]() { return json(HasModelRule(form, byRef)); }).get<bool>()) {
					Fail("failed", Status());
				}
				Made::Drop(Made::Kind::Rule, mine);
				return { { "removed", mine }, { "status", Status() } };
			}
			SelectObject(id, a_args);
			if (a_do == "state") {
				return ModelState();
			}
			if (a_do == "preview") {
				const auto params = a_args.contains("params") && a_args["params"].is_object() ? a_args["params"] : json::object();
				const auto index = Integer(params, "index", 0, 10000);
				if (!index) {
					Fail("bad_args", "'params' is {\"index\": n} of the variants that state lists");
				}
				OnMain([=]() -> json {
					if (static_cast<std::size_t>(*index) >= Session()->GetSnapshot().meshVariants.size()) {
						Fail("no_such", "there is no variant with this index");
					}
					Session()->SelectMeshVariant(static_cast<std::size_t>(*index));
					return {};
				});
				Settle();
				return ModelState();
			}
			if (a_do == "revert") {
				OnMain([]() -> json {
					Session()->RevertPreview();
					return {};
				});
				Settle();
				return ModelState();
			}
			if (a_do == "save") {
				OnMain([=]() -> json {
					if (!Session()->GetSnapshot().meshDirty) {
						Fail("nothing", "the object shows no other model; preview one first");
					}
					if (HasModelRule(form, byRef) && !Made::Has(Made::Kind::Rule, mine)) {
						Fail("players", "the player has a saved model here; revert the preview or take another object");
					}
					Session()->SetOverrideMode(byRef ? Override::OverrideMode::ThisReference : Override::OverrideMode::ThisBaseForm);
					Session()->ConfirmAndSave();
					return {};
				});
				if (!WaitFor(8000ms, &OnMain, []() { return !Session()->GetSnapshot().meshDirty; })) {
					Fail("not_saved", Status());
				}
				if (OnMain([=]() { return json(HasModelRule(form, byRef)); }).get<bool>()) {
					Made::Add(Made::Kind::Rule, mine);
				}
				return ModelState();
			}
			Fail("bad_args", "'do' must be one of: list, state, preview, save, revert, remove");
		}

		json Rule(const json& a_args, std::size_t)
		{
			const auto kind = Text(a_args, "kind").value_or("");
			const auto what = Text(a_args, "do").value_or("list");
			if (kind == "light") return RuleOf<LightKind>(kind, what, a_args);
			if (kind == "vfx") return RuleOf<VfxKind>(kind, what, a_args);
			if (kind == "material" || kind == "texture") return RuleOf<MaterialKind>("material", what, a_args);
			if (kind == "shader") return RuleOf<ShaderKind>(kind, what, a_args);
			if (kind == "sound") return RuleOf<SoundKind>(kind, what, a_args);
			if (kind == "model") return ModelRule(what, a_args);
			Fail("bad_args", "'kind' must be one of: light, vfx, material, texture, shader, sound, model; positions are `edit`");
		}

		// ------------------------------------------------------------------ log

		json Log(const json& a_args, std::size_t a_room)
		{
			const auto count = static_cast<std::size_t>(Integer(a_args, "lines", 1, 500).value_or(30));
			const bool all = Flag(a_args, "all").value_or(false);
			const auto filter = FormUtils::ToLower(Text(a_args, "filter").value_or(""));
			auto       path = logger::log_directory();
			if (!path) {
				Fail("failed", "the log folder is not known");
			}
			std::ifstream in(*path / "Krypton.log", std::ios::binary);
			if (!in) {
				Fail("failed", "Krypton.log cannot be read");
			}
			std::deque<std::string> lines;
			std::size_t             matching = 0;
			for (std::string l; std::getline(in, l);) {
				if (!l.empty() && l.back() == '\r') {
					l.pop_back();
				}
				const bool bad = l.find("] [warning] [") != std::string::npos || l.find("] [error] [") != std::string::npos || l.find("] [critical] [") != std::string::npos;
				if ((!all && !bad) || (!filter.empty() && FormUtils::ToLower(l).find(filter) == std::string::npos)) {
					continue;
				}
				++matching;
				lines.push_back(std::move(l));
				if (lines.size() > count) {
					lines.pop_front();
				}
			}
			std::size_t used = 1024;
			for (const auto& l : lines) {
				used += Dump(l).size() + 1;
			}
			while (used > a_room && !lines.empty()) {
				used -= Dump(lines.front()).size() + 1;
				lines.pop_front();
			}
			return { { "matching", matching }, { "lines", lines } };
		}

		constexpr Command kCommands[] = {
			{ "edit", "Change existing objects as the gizmo and Delete object do; the player's own changes are never touched.",
				R"({"do":"str?","form_id":"int|str?","x":"float?","y":"float?","z":"float?","pitch":"float?","roll":"float?","yaw":"float?","scale":"float?","static_lock":"bool?","no_collision":"bool?","project":"str?","save":"bool?","discard":"bool?"})", &Edit },
			{ "rule", "Light, VFX, material, shader, sound and model rules: preview, save, remove what was saved from here.",
				R"({"kind":"str","do":"str?","form_id":"int|str?","scope":"str?","key":"str?","params":"dict?","save":"bool?","discard":"bool?"})", &Rule },
			{ "log", "The last warnings and errors of Krypton's log.", R"({"lines":"int?","all":"bool?","filter":"str?"})", &Log },
		};
	}

	std::span<const Command> EditCommands() { return kCommands; }
}
