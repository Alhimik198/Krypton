#include "Core/DataPlace.h"

#include <nlohmann/json.hpp>


namespace Krypton::Core::DataPlace
{
	namespace
	{
		namespace fs = std::filesystem;

		const fs::path kDir = fs::path{ "SKSE" } / "Plugins" / "Krypton";
		constexpr const char* kMarker = "Krypton_Home.json";
		constexpr const char* kBos = "zz_Krypton_SWAP.ini";
		constexpr const char* kMovedExt = ".moved";

		std::mutex            g_lock;
		Layout                g_layout;
		Info                  g_info;
		std::vector<fs::path> g_olds;  // files the present place was copied from

		std::string Utf8(const fs::path& a_p)
		{
			const auto s = a_p.u8string();
			return { reinterpret_cast<const char*>(s.data()), s.size() };
		}
		fs::path FromUtf8(const std::string& a_s) { return fs::path{ std::u8string(reinterpret_cast<const char8_t*>(a_s.data()), a_s.size()) }; }

		std::wstring Fold(const fs::path& a_p)
		{
			auto s = a_p.lexically_normal().wstring();
			std::ranges::replace(s, L'/', L'\\');
			std::ranges::transform(s, s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
			while (!s.empty() && s.back() == L'\\') {
				s.pop_back();
			}
			return s;
		}
		bool Same(const fs::path& a, const fs::path& b) { return Fold(a) == Fold(b); }

		std::optional<std::string> ReadAll(const fs::path& a_p)
		{
			std::ifstream in(a_p, std::ios::binary);
			if (!in) {
				return std::nullopt;
			}
			std::string s{ std::istreambuf_iterator<char>(in), {} };
			return in.bad() ? std::nullopt : std::optional{ std::move(s) };
		}

		bool WriteAll(const fs::path& a_p, const std::string& a_text)
		{
			std::error_code ec;
			fs::create_directories(a_p.parent_path(), ec);
			std::ofstream out(a_p, std::ios::binary | std::ios::trunc);
			out.write(a_text.data(), static_cast<std::streamsize>(a_text.size()));
			out.close();
			return out.good();
		}

		struct Marker
		{
			fs::path              root;
			bool                  seen{ false };
			fs::path              from;
			std::vector<fs::path> olds;
		};

		std::optional<Marker> ReadMarker(const fs::path& a_root)
		{
			const auto text = ReadAll(a_root / kDir / kMarker);
			if (!text) {
				return std::nullopt;
			}
			Marker m;
			m.root = a_root;
			try {
				const auto j = nlohmann::json::parse(*text);
				m.seen = j.value("seen", false);
				m.from = FromUtf8(j.value("from", std::string{}));
				for (const auto& o : j.value("olds", nlohmann::json::array())) {
					m.olds.push_back(FromUtf8(o.get<std::string>()));
				}
			} catch (const std::exception& e) {
				logger::error("[DataPlace] The marker in {} is damaged ({}); the folder is still used.", Utf8(a_root), e.what());
				m.seen = true;
			}
			return m;
		}

		bool WriteMarker(const Marker& a_m)
		{
			nlohmann::json j{ { "about", "Krypton keeps the player's rules, sets and backups in this folder. Do not delete this file." }, { "seen", a_m.seen },
				{ "from", Utf8(a_m.from) }, { "olds", nlohmann::json::array() } };
			for (const auto& o : a_m.olds) {
				j["olds"].push_back(Utf8(o));
			}
			return WriteAll(a_m.root / kDir / kMarker, j.dump(1, '\t'));
		}

		// Renames out of the way; a file already there under that name keeps it. Empty: it did not work.
		fs::path PutAside(const fs::path& a_p)
		{
			auto to = a_p;
			to += kMovedExt;
			std::error_code ec;
			for (int n = 2; fs::exists(to, ec) && n < 100; ++n) {
				to = a_p;
				to += std::format("{}{}", kMovedExt, n);
			}
			fs::rename(a_p, to, ec);
			return ec ? fs::path{} : to;
		}

		bool ShownInData(const fs::path& a_root) { return Same(g_layout.real(kDir / kMarker), a_root / kDir / kMarker); }

		// First start with the new place in Data: the files it was copied from are no longer needed.
		void Finish(Marker& a_m)
		{
			std::vector<fs::path> left;
			std::size_t           done = 0;
			std::error_code       ec;
			for (const auto& old : a_m.olds) {
				if (!fs::exists(old, ec)) {
					continue;
				}
				// The one Data shows is about to be read by Base Object Swapper: see FinishLate().
				if (Same(old.filename(), kBos) && Same(g_layout.real(kBos), old)) {
					left.push_back(old);
					continue;
				}
				if (!PutAside(old).empty()) {
					++done;
				} else {
					left.push_back(old);
				}
			}
			a_m.olds = std::move(left);
			a_m.seen = true;
			WriteMarker(a_m);
			logger::info("[DataPlace] The new place is in use; {} old file(s) renamed to *{}, {} left.", done, kMovedExt, a_m.olds.size());
		}

		void Fill(const Marker& a_m, State a_state)
		{
			g_info.state = a_state;
			g_info.root = a_m.root;
			g_info.kind = Same(a_m.root, g_layout.overwrite) ? Kind::Overwrite : Kind::Mod;
			g_info.mod = g_info.kind == Kind::Mod ? Utf8(a_m.root.filename()) : std::string{};
			g_olds = a_m.olds;
		}

		bool Skipped(const fs::path& a_rel)
		{
			const auto name = Fold(a_rel.filename());
			return Fold(*a_rel.begin()) == L"languages" || name.starts_with(Fold(kMarker)) || name.ends_with(L".tmp") || name.find(Fold(kMovedExt)) != std::wstring::npos;
		}
	}

	void Init(Layout a_layout)
	{
		std::scoped_lock lk(g_lock);
		g_layout = std::move(a_layout);
		g_layout.mods.make_preferred();
		g_layout.overwrite.make_preferred();
		g_info = {};
		g_olds.clear();
		g_info.root = g_layout.data;
		if (g_layout.overwrite.empty() || g_layout.mods.empty()) {
			g_info.state = State::Ready;
			logger::info("[DataPlace] No Mod Organizer found: Krypton's data are in Data.");
			return;
		}
		g_info.canChoose = true;

		std::vector<Marker> found;
		std::error_code     ec;
		std::vector<fs::path> roots{ g_layout.overwrite };
		for (const auto& e : fs::directory_iterator(g_layout.mods, ec)) {
			roots.push_back(e.path());
		}
		for (const auto& r : roots) {
			if (auto m = ReadMarker(r); m) {
				found.push_back(std::move(*m));
			}
		}
		// A move that was cut short after the new marker was written: the new place holds everything.
		if (found.size() == 2) {
			for (std::size_t i = 0; i < 2; ++i) {
				if (!found[i].from.empty() && Same(found[i].from, found[1 - i].root)) {
					PutAside(found[1 - i].root / kDir / kMarker);
					found.erase(found.begin() + static_cast<std::ptrdiff_t>(1 - i));
					break;
				}
			}
		}
		if (found.empty()) {
			logger::info("[DataPlace] No place chosen yet: Krypton's data stay under Data.");
			return;
		}
		auto       it = std::ranges::find_if(found, [](const Marker& m) { return ShownInData(m.root); });
		const bool shown = it != found.end();
		if (!shown) {
			// The panel's settings (language, size) come from there even so: prefer a folder that has them.
			it = std::ranges::find_if(found, [](const Marker& m) { std::error_code fec; return fs::exists(m.root / kDir / "Krypton_Settings.json", fec); });
			if (it == found.end()) {
				it = found.begin();
			}
		}
		for (const auto& m : found) {
			if (&m != &*it) {
				g_info.others.push_back(m.root);
				logger::warn("[DataPlace] {} also claims to hold Krypton's data. It is not used and nothing is merged.", Utf8(m.root));
			}
		}
		if (shown && (!it->seen || !it->olds.empty())) {
			Finish(*it);
		}
		Fill(*it, shown ? State::Ready : found.size() > 1 ? State::Conflict : it->seen ? State::Off : State::Waiting);
		if (const auto now = g_layout.real(kBos); shown && !now.empty() && !Same(now, it->root / kBos) &&
			std::ranges::none_of(it->olds, [&](const fs::path& o) { return Same(o, now); })) {
			g_info.hides = now;
			logger::warn("[DataPlace] Data shows another BOS file, {}, instead of Krypton's. Krypton did not put it there and leaves it alone.", Utf8(now));
		}
		logger::info("[DataPlace] Krypton's data: {} ({}).", Utf8(g_info.root),
			g_info.state == State::Ready ? "in use" : g_info.state == State::Waiting ? "not shown in Data yet" : g_info.state == State::Off ? "the mod is switched off" : "several places");
	}

	Info Get()
	{
		std::scoped_lock lk(g_lock);
		return g_info;
	}

	fs::path Root() { return Get().root; }
	fs::path SettingsDir() { return Root() / kDir; }
	bool     CanWrite()
	{
		const auto s = Get().state;
		return s != State::Off && s != State::Conflict;
	}
	fs::path WorkDir() { return CanWrite() ? SettingsDir() : SettingsDir() / "_off"; }
	fs::path BosFile() { return CanWrite() ? Root() / kBos : WorkDir() / kBos; }

	bool IsFolderName(const std::string& a_name)
	{
		const auto bad = [](unsigned char c) { return c < 32 || std::strchr("<>:\"/\\|?*", c) != nullptr; };
		return !a_name.empty() && a_name.size() <= 100 && a_name.front() != ' ' && a_name.back() != ' ' && a_name.back() != '.' && !std::ranges::any_of(a_name, bad);
	}

	fs::path ModsDir()
	{
		std::scoped_lock lk(g_lock);
		return g_info.canChoose ? g_layout.mods : fs::path{};
	}

	std::vector<fs::path> MovedFiles()
	{
		std::vector<fs::path> out;
		std::scoped_lock      lk(g_lock);
		if (g_info.state != State::Ready || !g_info.canChoose) {
			return out;
		}
		const auto isMoved = [](const fs::path& a_p) {
			auto n = Fold(a_p.filename());
			while (!n.empty() && std::iswdigit(n.back())) {
				n.pop_back();
			}
			return n.ends_with(Fold(kMovedExt));
		};
		std::error_code       ec;
		std::vector<fs::path> roots{ g_layout.overwrite };
		for (const auto& e : fs::directory_iterator(g_layout.mods, ec)) {
			roots.push_back(e.path());
		}
		for (const auto& e : fs::directory_iterator(g_layout.overwrite, ec)) {  // plugins replaced by an exported mod
			if (std::error_code fec; e.is_regular_file(fec) && Fold(e.path().filename()).find(L".esp.moved") != std::wstring::npos) {
				out.push_back(e.path());
			}
		}
		for (const auto& r : roots) {
			auto bos = r / kBos;
			for (int n = 1; n < 100; ++n) {
				auto p = bos;
				p += n == 1 ? std::string(kMovedExt) : std::format("{}{}", kMovedExt, n);
				if (!fs::exists(p, ec)) {
					break;
				}
				out.push_back(p);
			}
			std::error_code dec;
			for (auto it = fs::recursive_directory_iterator(r / kDir, dec); !dec && it != fs::recursive_directory_iterator(); it.increment(dec)) {
				if (std::error_code fec; it->is_regular_file(fec) && isMoved(it->path())) {
					out.push_back(it->path());
				}
			}
		}
		return out;
	}

	std::size_t DeleteMoved()
	{
		std::size_t n = 0;
		for (const auto& p : MovedFiles()) {
			std::error_code ec;
			n += fs::remove(p, ec) ? 1 : 0;
		}
		logger::info("[DataPlace] Deleted {} old file(s) (*{}) as the player asked.", n, kMovedExt);
		return n;
	}

	std::string CheckModName(const std::string& a_name)
	{
		if (!IsFolderName(a_name)) {
			return "This cannot be the name of a folder.";
		}
		std::scoped_lock lk(g_lock);
		std::error_code  ec;
		const auto       dir = g_layout.mods / FromUtf8(a_name);
		if (!Same(dir, g_info.root)) {
			for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
				if (std::error_code fec; !it->is_directory(fec)) {
					return "A mod of this name exists already.";
				}
			}
		}
		return {};
	}

	std::string Move(Kind a_to, const std::string& a_modName)
	{
		if (!Get().canChoose || a_to == Kind::Data) {
			return "Mod Organizer was not found.";
		}
		if (!CanWrite()) {
			return kOffText;
		}
		if (a_to == Kind::Mod) {
			if (auto why = CheckModName(a_modName); !why.empty()) {
				return why;
			}
		}
		std::scoped_lock lk(g_lock);
		const bool       first = g_info.state == State::Old;
		const auto       to = a_to == Kind::Overwrite ? g_layout.overwrite : g_layout.mods / FromUtf8(a_modName);
		if (!first && Same(to, g_info.root)) {
			return {};
		}

		// Relative path and real file, as Krypton uses them now.
		std::vector<std::pair<fs::path, fs::path>> files;
		std::error_code                            ec;
		const auto                                 base = g_info.root / kDir;
		for (auto it = fs::recursive_directory_iterator(base, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
			const auto      rel = it->path().lexically_relative(base);
			std::error_code fec;
			if (it->is_regular_file(fec) && !Skipped(rel)) {
				files.emplace_back(kDir / rel, it->path());
			}
		}
		if (ec && fs::exists(base)) {
			return "Krypton's folder could not be read.";
		}
		if (fs::exists(g_info.root / kBos, ec)) {
			files.emplace_back(kBos, g_info.root / kBos);
		}
		if (first) {
			for (auto& [rel, file] : files) {
				if (auto real = g_layout.real(rel); !real.empty()) {
					file = std::move(real);
				}
			}
		}

		Marker marker{ .root = to, .from = first ? fs::path{} : g_info.root };
		std::vector<fs::path>                      made;
		std::vector<std::pair<fs::path, fs::path>> aside;  // from, to
		const bool                                 newFolder = !fs::exists(to, ec);
		const auto                                 undo = [&](const char* a_why, const fs::path& a_file) {
            for (const auto& m : made) {
                fs::remove(m, ec);
            }
            for (const auto& [was, now] : aside) {
                fs::rename(now, was, ec);
            }
            if (newFolder) {
                fs::remove_all(to, ec);
            }
            logger::error("[DataPlace] Moving to {} failed at {}: {}", Utf8(to), Utf8(a_file), a_why);
            return std::format("{} ({})", "The files could not be copied; nothing was changed.", Utf8(a_file.filename()));
		};
		for (const auto& [rel, file] : files) {
			const auto dst = to / rel;
			if (Same(dst, file)) {
				continue;  // it lies there already
			}
			const auto text = ReadAll(file);
			if (!text) {
				return undo("not readable", file);
			}
			if (const auto have = ReadAll(dst); have) {
				if (*have != *text) {
					const auto now = PutAside(dst);  // another copy from earlier: kept under *.moved
					if (now.empty()) {
						return undo("the older copy there is in use", dst);
					}
					aside.emplace_back(dst, now);
				} else {
					marker.olds.push_back(file);
					continue;
				}
			}
			made.push_back(dst);
			if (!WriteAll(dst, *text) || ReadAll(dst) != text) {
				return undo("the copy differs", dst);
			}
			fs::last_write_time(dst, fs::last_write_time(file, ec), ec);
			marker.olds.push_back(file);
		}
		if (!WriteMarker(marker)) {
			made.push_back(to / kDir / kMarker);
			return undo("the marker could not be written", to / kDir / kMarker);
		}
		if (!first) {
			PutAside(g_info.root / kDir / kMarker);  // one valid marker; if this fails, `from` in the new one tells
		}
		Fill(marker, State::Waiting);
		if (ShownInData(to)) {
			g_info.state = State::Ready;  // the old files go at the next start all the same
		}
		logger::info("[DataPlace] {} file(s) copied to {}; the old ones stay until Data shows the new place.", made.size(), Utf8(to));
		return {};
	}

	void AfterBosWrite()
	{
		std::scoped_lock lk(g_lock);
		if (g_info.state != State::Waiting && g_info.state != State::Ready) {
			return;
		}
		for (const auto& old : g_olds) {
			std::error_code ec;
			if (Same(old.filename(), kBos) && fs::exists(old, ec)) {
				fs::copy_file(g_info.root / kBos, old, fs::copy_options::overwrite_existing, ec);
				if (ec) {
					logger::warn("[DataPlace] The BOS file in {} could not be kept the same: {}", Utf8(old), ec.message());
				}
			}
		}
	}

	void FinishLate()
	{
		std::scoped_lock lk(g_lock);
		if (g_info.state != State::Ready || !g_info.canChoose || g_olds.empty() || !ShownInData(g_info.root)) {
			return;
		}
		auto m = ReadMarker(g_info.root);
		if (!m) {
			return;
		}
		const auto mine = g_info.root / kBos;
		bool       changed = false;
		for (auto it = m->olds.begin(); it != m->olds.end();) {
			std::error_code ec;
			if (!Same(it->filename(), kBos)) {
				++it;
				continue;
			}
			if (!fs::exists(*it, ec)) {
				it = m->olds.erase(it);
				changed = true;
				continue;
			}
			const auto was = ReadAll(*it), now = ReadAll(mine);
			// Different and newer: somebody wrote into the old one. Both stay.
			if (!was || !now || (*was != *now && fs::last_write_time(*it, ec) > fs::last_write_time(mine, ec))) {
				logger::warn("[DataPlace] The old BOS file {} was changed by something else after the move: it stays.", Utf8(*it));
				++it;
				continue;
			}
			const auto to = PutAside(*it);
			if (to.empty()) {
				logger::warn("[DataPlace] The old BOS file {} is in use; trying again at the next start.", Utf8(*it));
				++it;
				continue;
			}
			logger::info("[DataPlace] The old BOS file is now {}; from the next start Data shows Krypton's.", Utf8(to));
			it = m->olds.erase(it);
			changed = true;
		}
		if (changed) {
			WriteMarker(*m);
			g_olds = m->olds;
		}
	}
}
