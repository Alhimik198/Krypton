#pragma once

namespace Krypton::MO2
{
	// Optional interoperation with the APIMoonSugar MO2 bridge
	// (HTTP JSON-RPC on 127.0.0.1:19000..19015, donors\APIMoonSugar\bridge_server.py).
	//
	// When Mod Organizer 2 is running with the bridge plugin, this gives the
	// authoritative mod order / paths straight from mobase.IOrganizer instead of
	// parsing ModOrganizer.ini from disk. Entirely optional: every call fails
	// silently and the disk parser stays the source of truth.
	struct BridgePaths
	{
		bool        ok{ false };
		std::string modsDir;
		std::string profileDir;
		std::string overwriteDir;
		std::string gameDir;
		std::string profileName;
		std::string bridgeVersion;
		std::uint16_t port{ 0 };
	};

	class BridgeClient
	{
	public:
		// Probes ports 19000..19015 for /api/status, then queries /api/paths.
		static BridgePaths QueryPaths();

		// Ordered mod names (highest priority first) via POST /api/mo2/call.
		// Empty when the bridge is unavailable or the call fails.
		static std::vector<std::string> QueryModOrder(std::uint16_t a_port);

		static bool IsAvailable();

	private:
		static std::optional<std::string> HttpGet(std::uint16_t a_port, const wchar_t* a_path);
		static std::optional<std::string> HttpPost(std::uint16_t a_port, const wchar_t* a_path, std::string_view a_body);

		// Minimal, dependency-free extraction of a "key": "value" pair.
		static std::string ExtractJsonString(std::string_view a_json, std::string_view a_key);
		static std::vector<std::string> ExtractJsonStringArray(std::string_view a_json, std::string_view a_key);
	};
}
