#include "Internal.h"
#include "Utils/FormUtils.h"

#include <zlib.h>

// Thumbnails kept on disk between game starts, in My Games\...\SKSE\KryptonThumbs (outside the
// mod manager's folders). One small file per model: its size, triangle count and the zlib-packed
// picture. The name is a hash of the object's plugin + id + model path, so another model for the
// same object makes a new picture.

namespace Krypton::UI::ModelPreview::Detail
{
	namespace
	{
		constexpr std::uint32_t kMagic = 'KTH1';

		struct FileHeader
		{
			std::uint32_t magic{ kMagic };
			std::uint32_t side{ 0 };
			float         size[3]{};
			std::uint32_t triangles{ 0 };
			std::uint32_t packed{ 0 };
		};

		std::filesystem::path Folder()
		{
			auto dir = logger::log_directory();
			return dir ? (*dir / "KryptonThumbs") : std::filesystem::path{};
		}

		std::uint64_t Fnv(std::string_view a_s)
		{
			std::uint64_t h = 1469598103934665603ull;
			for (const unsigned char c : a_s) {
				h = (h ^ c) * 1099511628211ull;
			}
			return h;
		}

		// Writes run on one worker thread so the render thread never waits on the disk.
		class Writer
		{
		public:
			static Writer& Get()
			{
				static Writer w;
				return w;
			}

			void Push(std::filesystem::path a_path, CachedThumb a_thumb)
			{
				{
					std::scoped_lock lk(lock_);
					if (queue_.size() > 64) {
						return;  // the next start makes them again
					}
					queue_.emplace_back(std::move(a_path), std::move(a_thumb));
				}
				cv_.notify_one();
				std::call_once(started_, [this]() { std::thread([this]() { Run(); }).detach(); });
			}

		private:
			void Run()
			{
				for (;;) {
					std::pair<std::filesystem::path, CachedThumb> job;
					{
						std::unique_lock lk(lock_);
						cv_.wait(lk, [this]() { return !queue_.empty(); });
						job = std::move(queue_.front());
						queue_.pop_front();
					}
					Write(job.first, job.second);
				}
			}

			static void Write(const std::filesystem::path& a_path, const CachedThumb& a_t)
			{
				const auto                raw = static_cast<uLong>(a_t.pixels.size() * sizeof(std::uint32_t));
				uLongf                    packedSize = compressBound(raw);
				std::vector<std::uint8_t> packed(packedSize);
				if (compress2(packed.data(), &packedSize, reinterpret_cast<const Bytef*>(a_t.pixels.data()), raw, 6) != Z_OK) {
					return;
				}
				FileHeader h;
				h.side = a_t.side;
				h.size[0] = a_t.size.x;
				h.size[1] = a_t.size.y;
				h.size[2] = a_t.size.z;
				h.triangles = a_t.triangles;
				h.packed = static_cast<std::uint32_t>(packedSize);
				std::error_code ec;
				std::filesystem::create_directories(a_path.parent_path(), ec);
				auto tmp = a_path;
				tmp += ".tmp";
				{
					std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
					out.write(reinterpret_cast<const char*>(&h), sizeof(h));
					out.write(reinterpret_cast<const char*>(packed.data()), static_cast<std::streamsize>(packedSize));
					if (!out) {
						return;
					}
				}
				std::filesystem::rename(tmp, a_path, ec);
			}

			std::mutex                                                lock_;
			std::condition_variable                                   cv_;
			std::deque<std::pair<std::filesystem::path, CachedThumb>> queue_;
			std::once_flag                                            started_;
		};
	}

	std::string ThumbKey(RE::FormID a_base)
	{
		auto*      form = RE::TESForm::LookupByID(a_base);
		auto*      model = form ? form->As<RE::TESModel>() : nullptr;
		const auto spec = FormUtils::FormatBosFormSpec(form);
		if (!model || spec.empty() || !model->GetModel()) {
			return {};
		}
		return std::format("{:016x}", Fnv(FormUtils::ToLower(std::format("{}|{}", spec, model->GetModel()))));
	}

	std::optional<CachedThumb> LoadThumb(const std::string& a_key, std::uint32_t a_side)
	{
		const auto dir = Folder();
		if (a_key.empty() || dir.empty()) {
			return std::nullopt;
		}
		std::ifstream in(dir / (a_key + ".kth"), std::ios::binary);
		FileHeader    h;
		if (!in || !in.read(reinterpret_cast<char*>(&h), sizeof(h)) || h.magic != kMagic || h.side != a_side || h.packed > (1u << 22)) {
			return std::nullopt;
		}
		std::vector<std::uint8_t> packed(h.packed);
		if (!in.read(reinterpret_cast<char*>(packed.data()), h.packed)) {
			return std::nullopt;
		}
		CachedThumb t;
		t.side = a_side;
		t.size = { h.size[0], h.size[1], h.size[2] };
		t.triangles = h.triangles;
		t.pixels.resize(static_cast<std::size_t>(a_side) * a_side);
		uLongf raw = static_cast<uLongf>(t.pixels.size() * sizeof(std::uint32_t));
		if (uncompress(reinterpret_cast<Bytef*>(t.pixels.data()), &raw, packed.data(), h.packed) != Z_OK || raw != t.pixels.size() * 4) {
			return std::nullopt;
		}
		return t;
	}

	void SaveThumb(const std::string& a_key, CachedThumb a_thumb)
	{
		const auto dir = Folder();
		if (!a_key.empty() && !dir.empty()) {
			Writer::Get().Push(dir / (a_key + ".kth"), std::move(a_thumb));
		}
	}

	std::size_t ClearThumbs()
	{
		std::size_t     n = 0;
		std::error_code ec;
		for (const auto& e : std::filesystem::directory_iterator(Folder(), ec)) {
			if (e.path().extension() == ".kth" && std::filesystem::remove(e.path(), ec)) {
				++n;
			}
		}
		return n;
	}
}
