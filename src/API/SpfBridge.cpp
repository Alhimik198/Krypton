#include "API/SpfBridge.h"

#include "API/SpfPluginApi.h"
#include "Building/BuildMode.h"
#include "Core/DataPlace.h"
#include "Core/MainTask.h"
#include "Items/ItemForge.h"
#include "KryptonVersion.h"
#include "Preview/PreviewSession.h"
#include "Runtime/EffectCommon.h"
#include "UI/BuildUI.h"
#include "UI/InspectorUI.h"
#include "UI/OverlayRenderer.h"
#include "UI/PanelRegistry.h"
#include "UI/ScriptPointer.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"
#include "Vision/VisionConfig.h"

#include <future>

namespace Krypton::API::SpfBridge
{
	namespace
	{
		constexpr const char* kPluginId = "Krypton";
		constexpr int         kProtocol = 1;
		constexpr auto        kStartWait = 2000ms;
		constexpr auto        kFinishWait = 8000ms;  // saving a plugin takes its time

		enum JobState : int
		{
			kWaiting,
			kRunning,
			kGivenUp
		};

		struct Job
		{
			std::atomic<int>      state{ kWaiting };
			std::promise<json>    result;
			std::function<json()> fn;

			void Run()
			{
				int expected = kWaiting;
				if (!state.compare_exchange_strong(expected, kRunning)) {
					return;
				}
				try {
					result.set_value(fn());
				} catch (...) {
					result.set_exception(std::current_exception());
				}
			}
		};

		std::mutex                       g_renderLock;
		std::deque<std::shared_ptr<Job>> g_renderJobs;

		json Await(const std::shared_ptr<Job>& a_job)
		{
			auto future = a_job->result.get_future();
			if (future.wait_for(kStartWait) != std::future_status::ready) {
				int expected = kWaiting;
				if (a_job->state.compare_exchange_strong(expected, kGivenUp)) {
					Fail("timeout", "the game did not get to it in time; nothing was done");
				}
				if (future.wait_for(kFinishWait) != std::future_status::ready) {
					Fail("no_answer", "it began but did not end in time; read the state again");
				}
			}
			return future.get();
		}
	}

	void Fail(std::string a_code, std::string a_text) { throw Error{ std::move(a_code), std::move(a_text) }; }

	json OnMain(std::function<json()> a_fn)
	{
		auto job = std::make_shared<Job>();
		job->fn = std::move(a_fn);
		Core::QueueMainTask([job]() { job->Run(); });
		return Await(job);
	}

	json OnRender(std::function<json()> a_fn)
	{
		auto job = std::make_shared<Job>();
		job->fn = std::move(a_fn);
		{
			std::scoped_lock lk(g_renderLock);
			g_renderJobs.push_back(job);
		}
		return Await(job);
	}

	void DrainRender()
	{
		std::deque<std::shared_ptr<Job>> jobs;
		{
			std::scoped_lock lk(g_renderLock);
			if (g_renderJobs.empty()) {
				return;
			}
			jobs.swap(g_renderJobs);
		}
		for (const auto& j : jobs) {
			j->Run();
		}
	}

	bool WaitFor(std::chrono::milliseconds a_most, json (*a_where)(std::function<json()>), const std::function<bool()>& a_done)
	{
		const auto end = std::chrono::steady_clock::now() + a_most;
		for (;;) {
			if (a_where([a_done]() { return json(a_done()); }).get<bool>()) {
				return true;
			}
			if (std::chrono::steady_clock::now() >= end) {
				return false;
			}
			std::this_thread::sleep_for(30ms);
		}
	}

	std::string Dump(const json& a_json) { return a_json.dump(-1, ' ', false, json::error_handler_t::replace); }

	double Num(float a_v) { return std::isfinite(a_v) ? std::round(static_cast<double>(a_v) * 1000.0) / 1000.0 : 0.0; }

	json Vec(const RE::NiPoint3& a_v) { return json::array({ Num(a_v.x), Num(a_v.y), Num(a_v.z) }); }

	void NeedGame()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* ui = RE::UI::GetSingleton();
		if (!player || !ui || !player->Is3DLoaded() || ui->IsMenuOpen(RE::MainMenu::MENU_NAME) || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME)) {
			Fail("not_in_game", "no game is being played");
		}
	}

	namespace
	{
		const json* Find(const json& a_args, const char* a_name)
		{
			const auto it = a_args.find(a_name);
			return it == a_args.end() || it->is_null() ? nullptr : &*it;
		}
	}

	std::optional<std::string> Text(const json& a_args, const char* a_name)
	{
		const auto* v = Find(a_args, a_name);
		if (!v) {
			return std::nullopt;
		}
		if (!v->is_string()) {
			Fail("bad_args", std::format("'{}' must be a string", a_name));
		}
		return v->get<std::string>();
	}

	std::optional<bool> Flag(const json& a_args, const char* a_name)
	{
		const auto* v = Find(a_args, a_name);
		if (!v) {
			return std::nullopt;
		}
		if (!v->is_boolean()) {
			Fail("bad_args", std::format("'{}' must be true or false", a_name));
		}
		return v->get<bool>();
	}

	std::optional<float> Number(const json& a_args, const char* a_name, float a_min, float a_max)
	{
		const auto* v = Find(a_args, a_name);
		if (!v) {
			return std::nullopt;
		}
		if (!v->is_number()) {
			Fail("bad_args", std::format("'{}' must be a number", a_name));
		}
		const auto d = v->get<double>();
		if (!(d >= a_min && d <= a_max)) {
			Fail("bad_args", std::format("'{}' must be from {} to {}", a_name, a_min, a_max));
		}
		return static_cast<float>(d);
	}

	std::optional<std::int64_t> Integer(const json& a_args, const char* a_name, std::int64_t a_min, std::int64_t a_max)
	{
		const auto* v = Find(a_args, a_name);
		if (!v) {
			return std::nullopt;
		}
		if (!v->is_number_integer()) {
			Fail("bad_args", std::format("'{}' must be a whole number", a_name));
		}
		// a number past int64 is unsigned here and would come out negative
		const bool huge = v->is_number_unsigned() && v->get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
		const auto n = huge ? 0 : v->get<std::int64_t>();
		if (huge || n < a_min || n > a_max) {
			Fail("bad_args", std::format("'{}' must be from {} to {}", a_name, a_min, a_max));
		}
		return n;
	}

	RE::FormID Form(const json& a_args, const char* a_name)
	{
		const auto* v = Find(a_args, a_name);
		if (!v) {
			return 0;
		}
		if (v->is_string()) {
			const auto id = FormUtils::ResolveFormSpec(v->get<std::string>());
			if (id == 0) {
				Fail("no_such", std::format("there is no form '{}'", v->get<std::string>()));
			}
			return id;
		}
		return static_cast<RE::FormID>(*Integer(a_args, a_name, 1, std::numeric_limits<std::uint32_t>::max()));
	}

	// ------------------------------------------------------------------ state, panel, select

	namespace
	{
		using Preview::PreviewSession;
		using UI::OverlayRenderer;
		using UI::PanelNeeds;
		using UI::PanelRegistry;

		json Unsaved(const Preview::SessionSnapshot& a_s)
		{
			json out = json::array();
			if (!a_s.active) {
				return out;
			}
			for (const auto& [name, dirty] : std::initializer_list<std::pair<const char*, bool>>{ { "form", a_s.isDirty }, { "model", a_s.meshDirty },
					 { "position", a_s.transDirty }, { "light", a_s.lightDirty }, { "vfx", a_s.vfxDirty }, { "material", a_s.matDirty },
					 { "shader", a_s.shaderDirty }, { "sound", a_s.soundDirty } }) {
				if (dirty) {
					out.push_back(name);
				}
			}
			return out;
		}

		std::string Joined(const json& a_names)
		{
			std::string out;
			for (const auto& n : a_names) {
				out += (out.empty() ? "" : ", ") + n.get<std::string>();
			}
			return out;
		}

		// Main thread.
		json Selected()
		{
			const auto s = PreviewSession::GetSingleton()->GetSnapshot();
			if (!s.active) {
				return nullptr;
			}
			const auto& r = s.report;
			json        out{ { "form_id", r.refFormID }, { "spec", r.refBosSpec }, { "name", r.objectDisplayName }, { "plugin", r.refPluginName },
                { "base", { { "form_id", r.currentBaseID }, { "editor_id", r.currentBaseEditorID }, { "plugin", r.currentBasePlugin } } }, { "model", r.currentModelPath },
                { "loaded", false } };
			if (const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(r.refFormID); ref) {
				const auto a = ref->GetAngle();
				out["loaded"] = ref->Is3DLoaded();
				out["disabled"] = ref->IsDisabled();
				out["position"] = Vec(ref->GetPosition());
				out["angle"] = Vec({ RE::rad_to_deg(a.x), RE::rad_to_deg(a.y), RE::rad_to_deg(a.z) });
				out["scale"] = Num(ref->GetScale());
			}
			return out;
		}

		json State(const json&, std::size_t)
		{
			auto game = OnMain([]() {
				const auto s = PreviewSession::GetSingleton()->GetSnapshot();
				json       blocked = json::array();
				if (auto* ui = RE::UI::GetSingleton(); ui) {
					if (ui->IsMenuOpen(RE::MainMenu::MENU_NAME)) blocked.push_back("main_menu");
					if (ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME)) blocked.push_back("loading_screen");
					if (ui->IsMenuOpen(RE::Console::MENU_NAME)) blocked.push_back("console");
					if (ui->GameIsPaused()) blocked.push_back("game_paused");
				}
				json modes = json::array();
				auto* cfg = Vision::VisionConfig::GetSingleton();
				for (std::size_t i = 0; i < static_cast<std::size_t>(Vision::VisionMode::Count); ++i) {
					if (const auto m = static_cast<Vision::VisionMode>(i); cfg->IsModeOn(m)) {
						modes.push_back(Vision::VisionModeKey(m));
					}
				}
				if (cfg->GetVision().showRadar) {
					modes.push_back("radar");
				}
				return json{ { "protocol", kProtocol }, { "version", KRYPTON_VERSION_STRING }, { "panel", OverlayRenderer::GetSingleton()->IsVisible() },
					{ "selected", Selected() }, { "unsaved", Unsaved(s) }, { "items_unsaved", Items::ItemForge::GetSingleton()->Dirty() }, { "can_undo", s.canUndoEdit }, { "can_redo", s.canRedoEdit }, { "undo", s.undoEditLabel },
					{ "redo", s.redoEditLabel }, { "status", s.statusMessage }, { "build", Building::BuildMode::GetSingleton()->IsActive() },
					{ "view_modes", std::move(modes) }, { "blocked", std::move(blocked) } };
			});
			auto ui = OnRender([]() {
				json messages = json::array();
				for (const auto& [time, text] : UI::Widgets::RecentMessages(5)) {
					messages.push_back({ { "time", time }, { "text", text } });
				}
				return json{ { "section", PanelRegistry::GetSingleton()->Selected() }, { "view_window", PanelRegistry::GetSingleton()->WindowOpen("ViewTab") }, { "messages", std::move(messages) }, { "dialog", UI::Widgets::IsDialogOpen() },
					{ "save_window", UI::BuildSave::IsOpen() }, { "pointer_held", UI::ScriptPointer::GetSingleton()->Held() } };
			});
			game["section"] = game["panel"].get<bool>() ? ui["section"] : json(nullptr);
			game["view_window"] = game["panel"].get<bool>() && ui["view_window"].get<bool>();
			game["message"] = ui["messages"].empty() ? json(nullptr) : ui["messages"][0]["text"];
			game["messages"] = std::move(ui["messages"]);
			game["pointer_held"] = ui["pointer_held"];
			if (ui["dialog"].get<bool>()) game["blocked"].push_back("dialog");
			if (ui["save_window"].get<bool>()) game["blocked"].push_back("save_window");
			if (OverlayRenderer::GetSingleton()->IsFreeLook()) game["blocked"].push_back("free_look");
			return game;
		}

		json Sections()
		{
			return OnRender([]() {
				UI::InspectorUI::RegisterSections();
				const bool active = PreviewSession::GetSingleton()->IsActive();
				json       list = json::array();
				for (const auto& p : PanelRegistry::GetSingleton()->All()) {
					list.push_back({ { "id", p.id }, { "title", p.title }, { "group", p.group },
						{ "available", p.needs == PanelNeeds::Always || (p.needs == PanelNeeds::Target) == active },
						{ "needs", p.needs == PanelNeeds::Always ? "nothing" : p.needs == PanelNeeds::Target ? "a selected object" : "no selected object" } });
				}
				return list;
			});
		}

		// What an open preview means for a step that would throw it away. Afterwards nothing is unsaved.
		void SettleUnsaved(const json& a_args)
		{
			const bool save = Flag(a_args, "save").value_or(false), discard = Flag(a_args, "discard").value_or(false);
			if (save && discard) {
				Fail("bad_args", "'save' and 'discard' exclude each other");
			}
			const auto names = OnMain([]() { return Unsaved(PreviewSession::GetSingleton()->GetSnapshot()); });
			if (names.empty()) {
				return;
			}
			if (!save && !discard) {
				Fail("unsaved", std::format("the selected object has unsaved previews ({}); say save: true or discard: true", Joined(names)));
			}
			OnMain([save]() -> json {
				auto* s = PreviewSession::GetSingleton();
				save ? s->SaveAllDirty() : s->RevertAllDirty();
				return {};
			});
			if (!WaitFor(5000ms, &OnMain, []() { return Unsaved(PreviewSession::GetSingleton()->GetSnapshot()).empty(); })) {
				const auto why = OnMain([]() { return json(PreviewSession::GetSingleton()->GetSnapshot().statusMessage); }).get<std::string>();
				Fail(save ? "not_saved" : "failed", why.empty() ? "the previews are still unsaved" : why);
			}
		}

		json PanelNow()
		{
			const auto section = OnRender([]() { return json(PanelRegistry::GetSingleton()->Selected()); });
			const bool open = OverlayRenderer::GetSingleton()->IsVisible();
			return { { "open", open }, { "section", open ? section : json(nullptr) } };
		}

		json Panel(const json& a_args, std::size_t)
		{
			const auto open = Flag(a_args, "open");
			const auto section = Text(a_args, "section");
			if (!open && !section) {
				auto out = PanelNow();
				out["sections"] = Sections();
				return out;
			}
			const bool visible = OverlayRenderer::GetSingleton()->IsVisible();
			if (open && !*open) {
				if (section) {
					Fail("bad_args", "a closed panel has no section");
				}
				if (visible) {
					SettleUnsaved(a_args);
					OnMain([]() -> json {
						PreviewSession::GetSingleton()->ClosePanel();
						return {};
					});
					WaitFor(2000ms, &OnMain, []() { return !OverlayRenderer::GetSingleton()->IsVisible(); });
				}
				return PanelNow();
			}
			if (section) {
				const auto sections = Sections();
				const auto it = std::ranges::find_if(sections, [&](const json& s) { return FormUtils::IEquals(s["id"].get<std::string>(), *section); });
				if (it == sections.end()) {
					Fail("no_such", std::format("there is no section '{}'; panel without arguments lists them", *section));
				}
				if (!(*it)["available"].get<bool>()) {
					Fail("not_available", std::format("the section '{}' needs {}", *section, (*it)["needs"].get<std::string>()));
				}
			}
			if (!visible) {
				if (!open) {
					Fail("window_closed", "the panel is closed; add open: true");
				}
				OnMain([]() -> json {
					NeedGame();
					auto* ui = RE::UI::GetSingleton();
					if (ui->GameIsPaused() || ui->IsApplicationMenuOpen() || ui->IsItemMenuOpen() || ui->IsModalMenuOpen()) {
						Fail("cannot_open", "a menu of the game is open");
					}
					PreviewSession::GetSingleton()->OpenPanel();
					return {};
				});
			}
			if (section) {
				// the first frame of an opened panel settles which section is shown
				OnRender([]() { return json(); });
				OnRender([id = *section]() -> json {
					for (const auto& p : PanelRegistry::GetSingleton()->All()) {
						if (FormUtils::IEquals(p.id, id)) {
							PanelRegistry::GetSingleton()->Select(p.id);
						}
					}
					return {};
				});
				OnRender([]() { return json(); });
				// a section with a window of its own stands beside the open one
				if (OnRender([id = *section]() {
						const auto& all = PanelRegistry::GetSingleton()->All();
						const auto  it = std::ranges::find_if(all, [&](const auto& p) { return FormUtils::IEquals(p.id, id); });
						return json(it != all.end() && it->place == UI::PanelPlace::Window);
					}).get<bool>()) {
					auto out = PanelNow();
					out["beside"] = std::exchange(out["section"], json(*section));
					return out;
				}
			}
			return PanelNow();
		}

		json Select(const json& a_args, std::size_t)
		{
			const bool clear = Flag(a_args, "clear").value_or(false);
			const auto id = Form(a_args, "form_id");
			if (clear == (id != 0)) {
				Fail("bad_args", "give 'form_id', or clear: true");
			}
			SelectObject(id, a_args);
			return OnMain([]() { return json{ { "selected", Selected() } }; });
		}

		constexpr Command kCommands[] = {
			{ "state", "Version, panel, selected object, unsaved edits, modes, last messages and what blocks input.", "{}", &State },
			{ "panel", "Open or close Krypton's panel and show a section; without arguments the sections.",
				R"({"open":"bool?","section":"str?","save":"bool?","discard":"bool?"})", &Panel },
			{ "select", "Select an object as a click in the world does, or clear the selection.",
				R"({"form_id":"int|str?","clear":"bool?","save":"bool?","discard":"bool?"})", &Select },
		};

		// ---- what the commands made ----

		constexpr std::array kMadeNames{ "placed", "moved", "deleted", "rules" };

		struct MadeFile
		{
			std::mutex                           lock;
			std::array<std::set<std::string>, 4> lists;
			bool                                 read{ false };
		};
		MadeFile g_made;

		std::filesystem::path MadePath() { return Runtime::GetKryptonDataDir() / "Krypton_ScriptMade.json"; }

		void ReadMadeLocked()
		{
			if (std::exchange(g_made.read, true)) {
				return;
			}
			std::ifstream in(MadePath(), std::ios::binary);
			const auto    j = in ? json::parse(in, nullptr, false) : json();
			for (std::size_t i = 0; i < kMadeNames.size(); ++i) {
				if (const auto it = j.is_object() ? j.find(kMadeNames[i]) : j.end(); j.is_object() && it != j.end() && it->is_array()) {
					for (const auto& v : *it) {
						if (v.is_string()) {
							g_made.lists[i].insert(v.get<std::string>());
						}
					}
				}
			}
		}

		void WriteMadeLocked()
		{
			if (!Core::DataPlace::CanWrite()) {
				return;
			}
			json j;
			for (std::size_t i = 0; i < kMadeNames.size(); ++i) {
				j[kMadeNames[i]] = g_made.lists[i];
			}
			std::error_code ec;
			std::filesystem::create_directories(MadePath().parent_path(), ec);
			std::ofstream out(MadePath(), std::ios::binary | std::ios::trunc);
			if (!(out << j.dump(1, '\t'))) {
				logger::error("[SPF] Could not write {}.", FormUtils::PathToUtf8(MadePath()));
			}
		}

		bool Reply(const json& a_json, bool a_ok, char* a_out, std::uint32_t a_cap)
		{
			auto text = Dump(a_json);
			if (text.size() + 1 > a_cap) {
				text = R"({"code":"failed","error":"failed: the answer does not fit"})";
				a_ok = false;
				if (text.size() + 1 > a_cap) {
					text.clear();
				}
			}
			std::memcpy(a_out, text.c_str(), text.size() + 1);
			return a_ok;
		}

		// The C callback of every command; a_user is its row. No exception leaves it.
		bool Run(const char* a_args, char* a_out, std::uint32_t a_cap, void* a_user)
		{
			if (!a_out || a_cap == 0 || !a_user) {
				return false;
			}
			a_out[0] = '\0';
			const auto& cmd = *static_cast<const Command*>(a_user);
			try {
				Error error;
				try {
					const auto args = json::parse(a_args && *a_args ? a_args : "{}", nullptr, false);
					if (!args.is_object()) {
						Fail("bad_args", "the arguments must be a JSON object");
					}
					return Reply(cmd.run(args, a_cap), true, a_out, a_cap);
				} catch (Error& e) {
					error = std::move(e);
				} catch (const std::exception& e) {
					logger::error("[SPF] {}: {}", cmd.name, e.what());
					error = { "failed", e.what() };
				}
				return Reply(json{ { "code", error.code }, { "error", error.code + ": " + error.text } }, false, a_out, a_cap);
			} catch (...) {
				return false;
			}
		}
	}

	namespace Made
	{
		void Add(Kind a_kind, const std::string& a_key)
		{
			std::scoped_lock lk(g_made.lock);
			ReadMadeLocked();
			if (g_made.lists[static_cast<std::size_t>(a_kind)].insert(a_key).second) {
				WriteMadeLocked();
			}
		}
		void Drop(Kind a_kind, const std::string& a_key)
		{
			std::scoped_lock lk(g_made.lock);
			ReadMadeLocked();
			if (g_made.lists[static_cast<std::size_t>(a_kind)].erase(a_key) > 0) {
				WriteMadeLocked();
			}
		}
		bool Has(Kind a_kind, const std::string& a_key)
		{
			std::scoped_lock lk(g_made.lock);
			ReadMadeLocked();
			return g_made.lists[static_cast<std::size_t>(a_kind)].contains(a_key);
		}
		std::set<std::string> All(Kind a_kind)
		{
			std::scoped_lock lk(g_made.lock);
			ReadMadeLocked();
			return g_made.lists[static_cast<std::size_t>(a_kind)];
		}
	}

	void Settle()
	{
		// Krypton's own steps queue one more behind themselves now and then.
		for (int i = 0; i < 3; ++i) {
			OnMain([]() { return json(); });
		}
	}

	void SelectObject(RE::FormID a_id, const json& a_args)
	{
		if (!OverlayRenderer::GetSingleton()->IsVisible()) {
			Fail("window_closed", "the panel is closed");
		}
		const auto now = OnMain([a_id]() {
			NeedGame();
			const auto s = PreviewSession::GetSingleton()->GetSnapshot();
			const auto current = s.active ? s.report.refFormID : 0;
			if (a_id == 0 || a_id == current) {
				return json(current);
			}
			const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id);
			if (!ref) {
				Fail("no_such", std::format("{:08X} is not an object in the world", a_id));
			}
			const auto* cell = ref->GetParentCell();
			if (ref->IsDeleted() || ref->IsDisabled()) {
				Fail("not_available", "the object is deleted or switched off");
			}
			if (!ref->Get3D() && !(cell && cell->IsAttached())) {
				Fail("not_loaded", "the object is not loaded nearby");
			}
			return json(current);
		}).get<RE::FormID>();
		if (now == a_id) {
			return;
		}
		SettleUnsaved(a_args);
		OnMain([a_id]() -> json {
			auto* s = PreviewSession::GetSingleton();
			if (a_id == 0) {
				s->Deselect();
			} else {
				s->InspectByRefSpec(FormUtils::FormatHexFormID(a_id));
			}
			return {};
		});
		const bool done = WaitFor(5000ms, &OnMain, [a_id]() {
			const auto s = PreviewSession::GetSingleton()->GetSnapshot();
			return a_id == 0 ? !s.active : s.active && s.report.refFormID == a_id;
		});
		if (!done) {
			const auto why = OnMain([]() { return json(PreviewSession::GetSingleton()->GetSnapshot().statusMessage); }).get<std::string>();
			Fail("failed", why.empty() ? "the selection did not change" : why);
		}
	}

	void Request()
	{
		// to everyone: its name is of no matter, and nobody answers when SPF is not there
		if (const auto* messaging = SKSE::GetMessagingInterface()) {
			messaging->Dispatch(SPF_MSG_REQUEST_API, nullptr, 0, nullptr);
		}
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		// another plugin's own request comes without a table
		if (!a_msg || a_msg->type != SPF_MSG_REQUEST_API || !a_msg->data || a_msg->dataLen < sizeof(SPF_PluginApiV1)) {
			return;
		}
		const auto* api = static_cast<const SPF_PluginApiV1*>(a_msg->data);
		static bool s_done = false;
		if (api->api_version < SPF_PLUGIN_API_VERSION || !api->register_plugin || !api->register_command || std::exchange(s_done, true)) {
			return;
		}
		std::size_t count = 0, all = 0;
		if (api->register_plugin(kPluginId, KRYPTON_VERSION_STRING)) {
			for (const auto commands : { std::span<const Command>(kCommands), UiCommands(), WorldCommands(), EditCommands(), ProjectCommands() }) {
				for (const auto& c : commands) {
					++all;
					count += api->register_command(kPluginId, c.name, c.doc, c.signature, &Run, const_cast<Command*>(&c)) ? 1 : 0;
				}
			}
		}
		logger::info("[SPF] The Elder Python Scrolls found: {} of {} commands registered.", count, all);
	}
}
