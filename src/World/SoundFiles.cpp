#include "Assets/BsaIndex.h"
#include "Utils/FormUtils.h"
#include "World/WorldLayers.h"

namespace Krypton::World::SoundFiles
{
	namespace
	{
		struct Index
		{
			std::once_flag                                 started;
			std::shared_mutex                              lock;
			std::unordered_map<std::uint64_t, std::string> paths;
		};

		Index& I()
		{
			static Index s;
			return s;
		}

		// The engine's own hashing of a path, guarded: it runs on names read from other people's archives.
		bool Hash(const char* a_path, RE::BSResource::ID& a_out) noexcept
		{
			__try {
				a_out.GenerateFromPath(a_path);
				return a_out.dir != 0 || a_out.file != 0;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}

		void Build()
		{
			const auto                                     t0 = std::chrono::steady_clock::now();
			std::unordered_map<std::uint64_t, std::string> map;
			const auto add = [&](const std::string& a_rel) {
				// Descriptors are hashed with or without the "sound\" folder, depending on who made them.
				const std::string  full = "sound\\" + a_rel;
				RE::BSResource::ID id{};
				if (Hash(full.c_str(), id)) {
					map.try_emplace(Key(id), full);
				}
				RE::BSResource::ID bare{};
				if (Hash(a_rel.c_str(), bare)) {
					map.try_emplace(Key(bare), full);
				}
			};
			// Loose files win over archives, so they go first.
			std::error_code ec;
			const auto      root = std::filesystem::path{ "Data" } / "Sound";
			for (auto it = std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, ec);
				 !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
				std::error_code fileEc;
				if (!it->is_regular_file(fileEc)) {
					continue;
				}
				auto rel = FormUtils::ToLower(FormUtils::PathToUtf8(it->path().lexically_relative(root)));
				std::ranges::replace(rel, '/', '\\');
				if (rel.ends_with(".wav") || rel.ends_with(".xwm")) {
					add(rel);
				}
			}
			for (const char* ext : { ".wav", ".xwm" }) {
				for (const auto& [path, archive] : Assets::BsaIndex::GetSingleton()->ListArchiveFiles("sound", ext)) {
					add(path);
				}
			}
			logger::info("[Sounds] Index of sound files: {} keys, {} ms.", map.size(),
				std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
			std::unique_lock lk(I().lock);
			I().paths = std::move(map);
		}
	}

	std::uint64_t Key(const RE::BSResource::ID& a_id)
	{
		return (static_cast<std::uint64_t>(a_id.dir) << 32) | a_id.file;
	}

	void Prepare()
	{
		std::call_once(I().started, []() {
			std::thread([]() {
				try {
					Build();
				} catch (const std::exception& e) {
					logger::error("[Sounds] Index of sound files failed: {}", e.what());
				}
			}).detach();
		});
	}

	std::string Find(std::uint64_t a_key)
	{
		std::shared_lock lk(I().lock);
		const auto       it = I().paths.find(a_key);
		return it != I().paths.end() ? it->second : std::string{};
	}
}
