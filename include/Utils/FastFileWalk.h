#pragma once

// Fast recursive Win32 directory walk (FindFirstFileExW with large fetch): far quicker than
// std::filesystem on thousands of MO2 mod folders. Paths handed to the callback are lower-case,
// backslash-separated and relative to the walked root, prefixed with a_relPrefixLower.

namespace Krypton::Utils
{
	namespace Detail
	{
		inline std::wstring EnsureLongWinPath(std::wstring a_path)
		{
			for (wchar_t& ch : a_path) {
				if (ch == L'/') {
					ch = L'\\';
				}
			}
			if (a_path.size() >= 240 && a_path.size() >= 2 && a_path[1] == L':' &&
			    !a_path.starts_with(LR"(\\?\)")) {
				return L"\\\\?\\" + a_path;
			}
			return a_path;
		}

		inline std::string WideToLowerUtf8(const wchar_t* a_wide)
		{
			if (!a_wide || a_wide[0] == L'\0') {
				return {};
			}
			const int len = ::WideCharToMultiByte(CP_UTF8, 0, a_wide, -1, nullptr, 0, nullptr, nullptr);
			if (len <= 1) {
				return {};
			}
			std::string out(static_cast<std::size_t>(len - 1), '\0');
			::WideCharToMultiByte(CP_UTF8, 0, a_wide, -1, out.data(), len, nullptr, nullptr);
			for (char& c : out) {
				if (c >= 'A' && c <= 'Z') {
					c = static_cast<char>(c - 'A' + 'a');
				}
			}
			return out;
		}
	}

	inline bool FastDirExistsW(const std::filesystem::path& a_dir) noexcept
	{
		if (a_dir.empty()) {
			return false;
		}
		const std::wstring lp = Detail::EnsureLongWinPath(a_dir.native());
		const DWORD        attr = ::GetFileAttributesW(lp.c_str());
		return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
	}

	template <typename Fn>
	void WalkFilesWin32(
		const std::filesystem::path& a_rootDir,
		std::string_view             a_relPrefixLower,
		Fn&&                         a_onFile)
	{
		if (!FastDirExistsW(a_rootDir)) {
			return;
		}

		struct DirFrame
		{
			std::wstring winDir;
			std::string  relPrefix;
		};

		std::wstring rootW = a_rootDir.native();
		for (wchar_t& ch : rootW) {
			if (ch == L'/') ch = L'\\';
		}
		while (!rootW.empty() && rootW.back() == L'\\') {
			rootW.pop_back();
		}

		std::string initRel(a_relPrefixLower);
		for (char& c : initRel) {
			if (c == '/') c = '\\';
			else if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
		}
		while (!initRel.empty() && initRel.back() == '\\') {
			initRel.pop_back();
		}

		std::vector<DirFrame> stack;
		stack.reserve(32);
		stack.push_back({ std::move(rootW), std::move(initRel) });

		std::string relBuf;
		relBuf.reserve(256);

		while (!stack.empty()) {
			DirFrame frame = std::move(stack.back());
			stack.pop_back();

			std::wstring searchPattern = Detail::EnsureLongWinPath(frame.winDir);
			searchPattern += L"\\*";

			WIN32_FIND_DATAW ffd{};
			HANDLE           hFind = ::FindFirstFileExW(
                searchPattern.c_str(),
                FindExInfoBasic,
                &ffd,
                FindExSearchNameMatch,
                nullptr,
                FIND_FIRST_EX_LARGE_FETCH);
			if (hFind == INVALID_HANDLE_VALUE) {
				continue;
			}

			do {
				const wchar_t* name = ffd.cFileName;
				if (name[0] == L'.' && (name[1] == L'\0' || (name[1] == L'.' && name[2] == L'\0'))) {
					continue;
				}

				const std::string lowerName = Detail::WideToLowerUtf8(name);
				if (lowerName.empty()) {
					continue;
				}

				relBuf.clear();
				if (!frame.relPrefix.empty()) {
					relBuf.append(frame.relPrefix);
					relBuf.push_back('\\');
				}
				relBuf.append(lowerName);

				if ((ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
					if ((ffd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
						continue;
					}
					std::wstring subDir = frame.winDir;
					subDir.push_back(L'\\');
					subDir.append(name);
					stack.push_back({ std::move(subDir), relBuf });
				} else {
					const std::uint64_t size64 =
						(static_cast<std::uint64_t>(ffd.nFileSizeHigh) << 32) |
						static_cast<std::uint64_t>(ffd.nFileSizeLow);
					const std::uint32_t size32 = size64 > (std::numeric_limits<std::uint32_t>::max)() ?
					                                 (std::numeric_limits<std::uint32_t>::max)() :
					                                 static_cast<std::uint32_t>(size64);
					a_onFile(relBuf, size32);
				}
			} while (::FindNextFileW(hFind, &ffd));

			::FindClose(hFind);
		}
	}
}
