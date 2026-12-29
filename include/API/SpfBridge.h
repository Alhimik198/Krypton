#pragma once

#include <nlohmann/json.hpp>

// Commands for The Elder Python Scrolls (SPF): what a script or a tester needs to see and drive Krypton
// without the mouse. docs/SPF_BRIDGE.md lists them. Without SPF nobody answers Request() and nothing here runs.
//
// SPF calls a command on its Python thread. Krypton's data belongs to two others: the game's task thread
// (Core::QueueMainTask) and the thread that draws. A command is queued to the one that owns what it needs
// and waited for with a time limit.

namespace Krypton::Building
{
	struct ProjectContent;
}

namespace Krypton::API::SpfBridge
{
	using json = nlohmann::json;

	void Request();  // kDataLoaded: asks SPF for its interface
	void OnMessage(SKSE::MessagingInterface::Message* a_msg);  // listener for messages of any plugin
	void DrainRender();  // the thread that draws, every frame

	// ---- shared by the command files (src/API) ----

	struct Error
	{
		std::string code;
		std::string text;
	};
	[[noreturn]] void Fail(std::string a_code, std::string a_text);

	struct Command
	{
		const char* name;
		const char* doc;
		const char* signature;
		json (*run)(const json& a_args, std::size_t a_room);  // a_room: bytes an answer may have
	};
	std::span<const Command> UiCommands();     // SpfUiCommands.cpp
	std::span<const Command> WorldCommands();  // SpfWorldCommands.cpp
	std::span<const Command> EditCommands();   // SpfEditCommands.cpp
	std::span<const Command> ProjectCommands();  // SpfProjectCommands.cpp

	// Run there and bring back what it returned or threw. "timeout": it never began and never will;
	// "no_answer": it began but did not end in time.
	json OnMain(std::function<json()> a_fn);
	json OnRender(std::function<json()> a_fn);
	// Asks a_done (true / false) again and again until it is so. False: not within a_most.
	bool WaitFor(std::chrono::milliseconds a_most, json (*a_where)(std::function<json()>), const std::function<bool()>& a_done);

	// Selects an object as `select` does (with its `save` / `discard`), when it is not selected already.
	void SelectObject(RE::FormID a_id, const json& a_args);
	// Everything queued to the main thread before this has run.
	void Settle();

	// What the commands made: placed objects, changes of existing objects, saved rules. Kept in
	// Data\SKSE\Plugins\Krypton\Krypton_ScriptMade.json, so that it can still be taken away after a restart.
	namespace Made
	{
		enum class Kind
		{
			Placed,  // PlacementStore id
			Moved,   // normalized spec of the reference
			Deleted,
			Rule  // "light|0|0x123~mod.esp"
		};
		void                  Add(Kind a_kind, const std::string& a_key);
		void                  Drop(Kind a_kind, const std::string& a_key);
		bool                  Has(Kind a_kind, const std::string& a_key);
		std::set<std::string> All(Kind a_kind);
	}

	// What of a project the commands did not make.
	Building::ProjectContent PlayersPart(const std::string& a_project);

	// The set `build save` writes to, by name. `project` keeps it in step: a project made or taken into use there is it.
	std::string TargetSet();
	void        UseSet(const std::string& a_name);  // empty: none

	std::string Dump(const json& a_json);
	double      Num(float a_v);  // inf / nan is not JSON
	json        Vec(const RE::NiPoint3& a_v);
	void        NeedGame();      // main thread

	// Arguments: missing or null gives nullopt, a wrong type is "bad_args".
	std::optional<std::string>  Text(const json& a_args, const char* a_name);
	std::optional<bool>         Flag(const json& a_args, const char* a_name);
	std::optional<float>        Number(const json& a_args, const char* a_name, float a_min, float a_max);
	std::optional<std::int64_t> Integer(const json& a_args, const char* a_name, std::int64_t a_min, std::int64_t a_max);
	RE::FormID                  Form(const json& a_args, const char* a_name);  // a number, "0x123" or "0x123~Plugin.esp"; 0 when missing
}
