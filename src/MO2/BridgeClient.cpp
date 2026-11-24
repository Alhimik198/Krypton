#include "MO2/BridgeClient.h"

#include <winhttp.h>

#pragma comment(lib, "winhttp.lib")

namespace Krypton::MO2
{
	namespace
	{
		constexpr std::uint16_t kFirstPort = 19000;
		constexpr std::uint16_t kLastPort = 19015;
		constexpr DWORD         kTimeoutMs = 700;  // The bridge is local; never stall the game.

		struct HandleGuard
		{
			HINTERNET h{ nullptr };
			~HandleGuard()
			{
				if (h) {
					::WinHttpCloseHandle(h);
				}
			}
			explicit operator bool() const { return h != nullptr; }
		};

		std::string JsonUnescape(std::string_view a_in)
		{
			std::string out;
			out.reserve(a_in.size());
			for (std::size_t i = 0; i < a_in.size(); ++i) {
				if (a_in[i] != '\\' || i + 1 >= a_in.size()) {
					out.push_back(a_in[i]);
					continue;
				}
				switch (a_in[++i]) {
				case 'n':  out.push_back('\n'); break;
				case 't':  out.push_back('\t'); break;
				case 'r':  out.push_back('\r'); break;
				case '"':  out.push_back('"'); break;
				case '\\': out.push_back('\\'); break;
				case '/':  out.push_back('/'); break;
				default:   out.push_back(a_in[i]); break;
				}
			}
			return out;
		}
	}

	std::optional<std::string> BridgeClient::HttpGet(std::uint16_t a_port, const wchar_t* a_path)
	{
		HandleGuard session{ ::WinHttpOpen(L"Krypton/1.1", WINHTTP_ACCESS_TYPE_NO_PROXY,
			WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0) };
		if (!session) {
			return std::nullopt;
		}
		::WinHttpSetTimeouts(session.h, kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs);

		HandleGuard connect{ ::WinHttpConnect(session.h, L"127.0.0.1", a_port, 0) };
		if (!connect) {
			return std::nullopt;
		}
		HandleGuard request{ ::WinHttpOpenRequest(connect.h, L"GET", a_path,
			nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) };
		if (!request) {
			return std::nullopt;
		}
		if (!::WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
			!::WinHttpReceiveResponse(request.h, nullptr)) {
			return std::nullopt;
		}

		std::string body;
		DWORD       available{ 0 };
		while (::WinHttpQueryDataAvailable(request.h, &available) && available > 0) {
			std::string chunk(available, '\0');
			DWORD       read{ 0 };
			if (!::WinHttpReadData(request.h, chunk.data(), available, &read)) {
				break;
			}
			body.append(chunk, 0, read);
			if (body.size() > (1u << 20)) {
				break;
			}
		}
		if (body.empty()) {
			return std::nullopt;
		}
		return body;
	}

	std::optional<std::string> BridgeClient::HttpPost(std::uint16_t a_port, const wchar_t* a_path, std::string_view a_body)
	{
		HandleGuard session{ ::WinHttpOpen(L"Krypton/1.1", WINHTTP_ACCESS_TYPE_NO_PROXY,
			WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0) };
		if (!session) {
			return std::nullopt;
		}
		::WinHttpSetTimeouts(session.h, kTimeoutMs, kTimeoutMs, kTimeoutMs, 2000);

		HandleGuard connect{ ::WinHttpConnect(session.h, L"127.0.0.1", a_port, 0) };
		if (!connect) {
			return std::nullopt;
		}
		HandleGuard request{ ::WinHttpOpenRequest(connect.h, L"POST", a_path,
			nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) };
		if (!request) {
			return std::nullopt;
		}

		static constexpr wchar_t kHeaders[] = L"Content-Type: application/json\r\n";
		if (!::WinHttpSendRequest(request.h, kHeaders, static_cast<DWORD>(-1),
				const_cast<char*>(a_body.data()), static_cast<DWORD>(a_body.size()),
				static_cast<DWORD>(a_body.size()), 0) ||
			!::WinHttpReceiveResponse(request.h, nullptr)) {
			return std::nullopt;
		}

		std::string body;
		DWORD       available{ 0 };
		while (::WinHttpQueryDataAvailable(request.h, &available) && available > 0) {
			std::string chunk(available, '\0');
			DWORD       read{ 0 };
			if (!::WinHttpReadData(request.h, chunk.data(), available, &read)) {
				break;
			}
			body.append(chunk, 0, read);
			if (body.size() > (4u << 20)) {
				break;
			}
		}
		if (body.empty()) {
			return std::nullopt;
		}
		return body;
	}

	std::string BridgeClient::ExtractJsonString(std::string_view a_json, std::string_view a_key)
	{
		const std::string needle = std::format("\"{}\"", a_key);
		auto              pos = a_json.find(needle);
		if (pos == std::string_view::npos) {
			return {};
		}
		pos = a_json.find(':', pos + needle.size());
		if (pos == std::string_view::npos) {
			return {};
		}
		++pos;
		while (pos < a_json.size() && (a_json[pos] == ' ' || a_json[pos] == '\t' || a_json[pos] == '\n' || a_json[pos] == '\r')) {
			++pos;
		}
		if (pos >= a_json.size() || a_json[pos] != '"') {
			return {};
		}
		++pos;
		std::string out;
		for (; pos < a_json.size(); ++pos) {
			if (a_json[pos] == '\\' && pos + 1 < a_json.size()) {
				out.push_back(a_json[pos]);
				out.push_back(a_json[pos + 1]);
				++pos;
				continue;
			}
			if (a_json[pos] == '"') {
				break;
			}
			out.push_back(a_json[pos]);
		}
		return JsonUnescape(out);
	}

	std::vector<std::string> BridgeClient::ExtractJsonStringArray(std::string_view a_json, std::string_view a_key)
	{
		std::vector<std::string> out;
		const std::string        needle = std::format("\"{}\"", a_key);
		auto                     pos = a_json.find(needle);
		if (pos == std::string_view::npos) {
			return out;
		}
		pos = a_json.find('[', pos + needle.size());
		if (pos == std::string_view::npos) {
			return out;
		}
		const auto end = a_json.find(']', pos);
		if (end == std::string_view::npos) {
			return out;
		}

		const auto body = a_json.substr(pos + 1, end - pos - 1);
		for (std::size_t i = 0; i < body.size(); ++i) {
			if (body[i] != '"') {
				continue;
			}
			std::string item;
			for (++i; i < body.size(); ++i) {
				if (body[i] == '\\' && i + 1 < body.size()) {
					item.push_back(body[i]);
					item.push_back(body[i + 1]);
					++i;
					continue;
				}
				if (body[i] == '"') {
					break;
				}
				item.push_back(body[i]);
			}
			if (!item.empty()) {
				out.push_back(JsonUnescape(item));
			}
		}
		return out;
	}

	bool BridgeClient::IsAvailable()
	{
		return QueryPaths().ok;
	}

	BridgePaths BridgeClient::QueryPaths()
	{
		BridgePaths result;

		for (std::uint16_t port = kFirstPort; port <= kLastPort; ++port) {
			const auto status = HttpGet(port, L"/api/status");
			if (!status) {
				continue;
			}
			if (status->find("\"status\"") == std::string::npos) {
				continue;
			}

			result.port = port;
			result.bridgeVersion = ExtractJsonString(*status, "bridge_version");
			result.profileName = ExtractJsonString(*status, "profile");
			result.gameDir = ExtractJsonString(*status, "game_path");

			std::string paths = status->find("\"mods_path\"") != std::string::npos ? *status : std::string{};
			if (paths.empty()) {
				if (const auto body = HttpGet(port, L"/api/paths"); body) {
					paths = *body;
				}
			}
			if (!paths.empty()) {
				result.modsDir = ExtractJsonString(paths, "mods_path");
				result.overwriteDir = ExtractJsonString(paths, "overwrite_path");
				if (result.gameDir.empty()) {
					result.gameDir = ExtractJsonString(paths, "game_path");
				}
				const auto basePath = ExtractJsonString(paths, "base_path");
				if (!basePath.empty() && !result.profileName.empty()) {
					result.profileDir = std::format("{}/profiles/{}", basePath, result.profileName);
				}
			}

			result.ok = !result.modsDir.empty();
			if (result.ok) {
				return result;
			}
		}
		return result;
	}

	std::vector<std::string> BridgeClient::QueryModOrder(std::uint16_t a_port)
	{
		// mobase: organizer.modList().allModsByProfilePriority() -> ascending priority.
		static constexpr std::string_view kBody =
			R"({"method":"modList.allModsByProfilePriority","args":[]})";

		const auto response = HttpPost(a_port, L"/api/mo2/call", kBody);
		if (!response) {
			return {};
		}
		auto mods = ExtractJsonStringArray(*response, "result");
		// Returned ascending (lowest priority first); callers want highest first.
		std::ranges::reverse(mods);
		return mods;
	}
}
