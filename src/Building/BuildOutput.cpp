#include "Building/BuildOutput.h"
#include "Core/DataPlace.h"
#include "MO2/ModIndex.h"
#include "Utils/FormUtils.h"

namespace Krypton::Building::Output
{
	namespace
	{
		std::atomic<Place> g_place{ Place::Overwrite };

		std::mutex                                             g_lock;
		std::unordered_map<std::wstring, std::filesystem::path> g_resolved;  // lower-case Data-relative path -> real path

		std::wstring Key(const std::filesystem::path& a_rel)
		{
			auto s = a_rel.lexically_normal().wstring();
			std::ranges::replace(s, L'/', L'\\');
			std::ranges::transform(s, s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
			return s;
		}
	}

	void SetPlace(Place a_place)
	{
		if (g_place.exchange(a_place) != a_place) {
			std::scoped_lock lk(g_lock);
			g_resolved.clear();  // files not written yet go to the new place
		}
	}
	Place GetPlace() { return g_place.load(); }

	std::filesystem::path RealPath(const std::filesystem::path& a_virtual)
	{
		const HANDLE h = ::CreateFileW(a_virtual.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
			OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
		if (h == INVALID_HANDLE_VALUE) {
			return {};
		}
		std::wstring buf(1024, L'\0');
		DWORD        n = ::GetFinalPathNameByHandleW(h, buf.data(), static_cast<DWORD>(buf.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
		if (n >= buf.size()) {
			buf.resize(n + 1);
			n = ::GetFinalPathNameByHandleW(h, buf.data(), static_cast<DWORD>(buf.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
		}
		::CloseHandle(h);
		if (n == 0 || n >= buf.size()) {
			return {};
		}
		buf.resize(n);
		if (buf.starts_with(LR"(\\?\UNC\)")) {
			buf = L"\\\\" + buf.substr(8);
		} else if (buf.starts_with(LR"(\\?\)")) {
			buf = buf.substr(4);
		}
		return std::filesystem::path{ buf };
	}

	bool MakeFolder(const std::filesystem::path& a_dir, std::string& a_outError)
	{
		namespace fs = std::filesystem;
		std::error_code ec, ignored;
		if (fs::is_directory(a_dir, ignored)) {
			return true;
		}
		fs::create_directories(a_dir, ec);
		if (fs::is_directory(a_dir, ignored)) {
			return true;
		}
		const auto rel = a_dir.lexically_relative("Data");
		if (HasMO2() && !rel.empty() && *rel.begin() != "..") {
			const auto overwrite = MO2::ModIndex::GetSingleton()->GetOverwriteDir();
			fs::path   part;
			for (const auto& name : rel) {
				const auto above = part;
				part /= name;
				const auto dir = fs::path{ "Data" } / part;
				if (fs::is_directory(dir, ignored)) {
					continue;
				}
				fs::create_directories(overwrite / above, ignored);  // where MO2 is going to look for it
				fs::create_directory(dir, ec);
				if (!fs::is_directory(dir, ignored)) {
					break;
				}
			}
			if (fs::is_directory(a_dir, ignored)) {
				return true;
			}
		}
		a_outError = std::format("cannot create '{}': {}", FormUtils::PathToUtf8(a_dir), ec ? ec.message() : std::string{ "it is not there afterwards" });
		return false;
	}

	bool HasMO2()
	{
		auto* mo2 = MO2::ModIndex::GetSingleton();
		return mo2->IsReady() && !mo2->GetOverwriteDir().empty();
	}

	std::filesystem::path KryptonModDir()
	{
		static std::once_flag        once;
		static std::filesystem::path dir;
		std::call_once(once, []() {
			HMODULE self = nullptr;
			if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
					reinterpret_cast<LPCWSTR>(&KryptonModDir), &self)) {
				return;
			}
			std::wstring name(MAX_PATH * 2, L'\0');
			const DWORD  n = ::GetModuleFileNameW(self, name.data(), static_cast<DWORD>(name.size()));
			if (n == 0 || n >= name.size()) {
				return;
			}
			name.resize(n);
			auto real = RealPath(name);
			if (real.empty()) {
				real = name;
			}
			// <mod>\SKSE\Plugins\Krypton.dll
			const auto plugins = real.parent_path();
			const auto skse = plugins.parent_path();
			if (FormUtils::ToLower(plugins.filename().string()) == "plugins" && FormUtils::ToLower(skse.filename().string()) == "skse") {
				dir = skse.parent_path();
			}
		});
		return dir;
	}

	std::filesystem::path RootFor(Place a_place)
	{
		if (Core::DataPlace::Get().canChoose && Core::DataPlace::Get().state != Core::DataPlace::State::Old) {
			return Core::DataPlace::Root();  // the place the player chose
		}
		if (HasMO2()) {
			if (a_place == Place::KryptonMod && !KryptonModDir().empty()) {
				return KryptonModDir();
			}
			auto dir = MO2::ModIndex::GetSingleton()->GetOverwriteDir();
			return dir.make_preferred();
		}
		return std::filesystem::path{ "Data" };
	}

	std::filesystem::path PathFor(const std::filesystem::path& a_dataRel)
	{
		const auto key = Key(a_dataRel);
		{
			std::scoped_lock lk(g_lock);
			if (const auto it = g_resolved.find(key); it != g_resolved.end()) {
				return it->second;
			}
		}
		auto path = RealPath(std::filesystem::path{ "Data" } / a_dataRel);
		if (path.empty()) {
			// Not seen by the game yet. A copy written earlier this session to the other place is
			// kept using, so there are never two.
			const auto      other = RootFor(GetPlace() == Place::Overwrite ? Place::KryptonMod : Place::Overwrite) / a_dataRel;
			std::error_code ec;
			path = std::filesystem::exists(other, ec) ? other : RootFor(GetPlace()) / a_dataRel;
		}
		std::scoped_lock lk(g_lock);
		return g_resolved.try_emplace(key, path).first->second;
	}
}
