#include "MO2/LooseIndex.h"
#include "Utils/FastFileWalk.h"
#include "Utils/FormUtils.h"

namespace Krypton::MO2
{
	namespace
	{
		// Asset roots worth indexing: what models, materials and the diagnostics refer to.
		constexpr std::array<std::pair<const wchar_t*, const char*>, 5> kRoots{ {
			{ L"meshes", "meshes" },
			{ L"textures", "textures" },
			{ L"materials", "materials" },
			{ L"sound", "sound" },
			{ L"scripts", "scripts" },
		} };
	}

	LooseIndex* LooseIndex::GetSingleton()
	{
		static LooseIndex instance;
		return &instance;
	}

	std::string LooseIndex::NormalizeKey(std::string_view a_path)
	{
		std::string p = FormUtils::ToLower(FormUtils::Trim(a_path));
		std::ranges::replace(p, '/', '\\');
		while (!p.empty() && p.front() == '\\') {
			p.erase(p.begin());
		}
		if (p.starts_with("data\\")) {
			p.erase(0, 5);
		}
		return p;
	}

	void LooseIndex::RebuildAsync(std::vector<Root> a_roots)
	{
		const auto gen = generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
		std::thread([this, gen, roots = std::move(a_roots)]() mutable {
			const auto t0 = std::chrono::steady_clock::now();

			// Lowest priority first: each later hit becomes the new head, so chains run winner first.
			std::ranges::stable_sort(roots, {}, &Root::priority);

			std::vector<Hit>                               pool;
			std::unordered_map<std::string, std::uint32_t> heads;
			pool.reserve(131072);
			heads.reserve(131072);

			for (std::size_t ri = 0; ri < roots.size(); ++ri) {
				if (generation_.load(std::memory_order_acquire) != gen) {
					return;  // superseded
				}
				for (const auto& [dirW, prefix] : kRoots) {
					Utils::WalkFilesWin32(roots[ri].path / dirW, prefix, [&](const std::string& a_rel, std::uint32_t a_size) {
						const auto idx = static_cast<std::uint32_t>(pool.size());
						auto [it, inserted] = heads.try_emplace(a_rel, idx);
						const std::int32_t prev = inserted ? -1 : static_cast<std::int32_t>(it->second);
						it->second = idx;
						pool.push_back(Hit{ static_cast<std::int32_t>(ri), a_size, prev });
					});
				}
			}

			if (generation_.load(std::memory_order_acquire) != gen) {
				return;
			}
			const auto files = pool.size();
			const auto unique = heads.size();
			{
				std::unique_lock lock(mutex_);
				roots_ = std::move(roots);
				pool_ = std::move(pool);
				headByPath_ = std::move(heads);
			}
			ready_.store(true, std::memory_order_release);
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
			logger::info("[LooseIndex] Indexed {} loose asset files ({} unique paths) from {} folders in {} ms.",
				files, unique, roots_.size(), ms);
		}).detach();
	}

	bool LooseIndex::Contains(std::string_view a_relativePath) const
	{
		if (!IsReady()) {
			return false;
		}
		const auto       key = NormalizeKey(a_relativePath);
		std::shared_lock lock(mutex_);
		return headByPath_.contains(key);
	}

	std::vector<LooseFile> LooseIndex::Find(std::string_view a_relativePath) const
	{
		std::vector<LooseFile> out;
		if (!IsReady()) {
			return out;
		}
		const auto       key = NormalizeKey(a_relativePath);
		std::shared_lock lock(mutex_);
		const auto       it = headByPath_.find(key);
		if (it == headByPath_.end()) {
			return out;
		}
		const auto rel = std::filesystem::path(std::u8string(key.begin(), key.end()));
		for (std::int32_t i = static_cast<std::int32_t>(it->second); i >= 0; i = pool_[i].next) {
			const auto& hit = pool_[i];
			const auto& root = roots_[hit.root];
			out.push_back(LooseFile{ root.modName, root.path / rel, root.priority, hit.size });
		}
		return out;
	}

	std::vector<std::pair<std::string, std::string>> LooseIndex::List(std::string_view a_root, std::string_view a_ext) const
	{
		std::vector<std::pair<std::string, std::string>> out;
		const auto                                       prefix = std::string(a_root) + '\\';
		std::shared_lock                                 lock(mutex_);
		for (const auto& [path, head] : headByPath_) {
			if (path.starts_with(prefix) && path.ends_with(a_ext)) {
				out.emplace_back(path.substr(prefix.size()), roots_[pool_[head].root].modName);
			}
		}
		return out;
	}

	std::size_t LooseIndex::FileCount() const
	{
		std::shared_lock lock(mutex_);
		return pool_.size();
	}
}
