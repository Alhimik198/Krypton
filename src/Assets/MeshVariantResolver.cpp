#include "Assets/MeshVariantResolver.h"
#include "History/EditHistory.h"
#include "Building/BuildOutput.h"
#include "Building/PlacementStore.h"
#include "Core/DataPlace.h"
#include "Runtime/ModelSwapEngine.h"
#include "Utils/FormUtils.h"

namespace Krypton::Assets
{
	namespace
	{
		// Where materialized variants land, relative to the (virtual) Data folder.
		constexpr std::string_view kVariantRoot = "Krypton";
		constexpr std::string_view kPreviewSubdir = "_preview";

		std::filesystem::path VirtualDataDir()
		{
			// SkyrimSE.exe runs with its own folder as the working directory, so a
			// relative "Data\..." write goes through the MO2 VFS.
			return std::filesystem::path{ "Data" };
		}

		constexpr const char* kSessionList = "Krypton_SessionModels.txt";

		// Path of a file found under Data\\meshes as rules write it, lower-case. By the names alone: filesystem::relative
		// follows MO2's folders to where they really lie, and meshes can lie in one mod and the file in another.
		std::string ModelKeyOf(const std::filesystem::path& a_file, const std::filesystem::path& a_meshes)
		{
			return FormUtils::ToLower(MeshVariantResolver::NormalizeModelPath(FormUtils::PathToUtf8(a_file.lexically_relative(a_meshes))));
		}

		// Nothing outside of this is ever deleted, whatever went wrong with the path.
		bool IsBelow(const std::string& a_key, std::string_view a_sub)
		{
			return a_key.starts_with(FormUtils::ToLower(std::string(kVariantRoot)) + "\\" + std::string(a_sub)) && a_key.find("..\\") == std::string::npos;
		}

		bool SameContent(const std::filesystem::path& a_a, const std::filesystem::path& a_b)
		{
			std::ifstream a(a_a, std::ios::binary), b(a_b, std::ios::binary);
			if (!a || !b) {
				return false;
			}
			std::vector<char> x(1 << 16), y(1 << 16);
			while (true) {
				a.read(x.data(), static_cast<std::streamsize>(x.size()));
				b.read(y.data(), static_cast<std::streamsize>(y.size()));
				if (a.gcount() != b.gcount() || a.bad() || b.bad() || std::memcmp(x.data(), y.data(), static_cast<std::size_t>(a.gcount())) != 0) {
					return false;
				}
				if (a.gcount() == 0) {
					return true;
				}
			}
		}

		std::string StripExtensionIgnoreCase(std::string_view a_name, std::string_view a_ext)
		{
			if (FormUtils::EndsWithIgnoreCase(a_name, a_ext)) {
				a_name.remove_suffix(a_ext.size());
			}
			return std::string{ a_name };
		}
	}

	void MeshVariantResolver::DropSessionCopies()
	{
		const auto               list = Core::DataPlace::SettingsDir() / kSessionList;
		std::vector<std::string> left;
		{
			std::ifstream in(list, std::ios::binary);
			for (std::string line; std::getline(in, line);) {
				const auto tab = line.find('\t');
				if (tab == std::string::npos) {
					continue;
				}
				const auto      path = [](const std::string& a_s) { return std::filesystem::path{ std::u8string(a_s.begin(), a_s.end()) }; };
				const auto      made = path(line.substr(0, tab)), keep = path(line.substr(tab + 1));
				std::error_code ec;
				if (!std::filesystem::exists(made, ec)) {
					continue;
				}
				// Exactly the file Krypton made, and its twin is safe.
				if (std::filesystem::equivalent(made, keep, ec) || ec || !SameContent(made, keep)) {
					continue;
				}
				if (std::filesystem::remove(made, ec) && !ec) {
					logger::info("[MeshVariantResolver] Deleted '{}': the same model is in the place of Krypton's data.", FormUtils::PathToUtf8(made));
				} else {
					left.push_back(line);
				}
			}
		}
		std::error_code ec;
		std::filesystem::remove(list, ec);
		for (const auto& l : left) {
			std::ofstream(list, std::ios::binary | std::ios::app) << l << '\n';
		}
	}

	MeshVariantResolver* MeshVariantResolver::GetSingleton()
	{
		static MeshVariantResolver singleton;
		return &singleton;
	}

	std::string MeshVariantResolver::NormalizeModelPath(std::string_view a_modelPath)
	{
		std::string out{ a_modelPath };
		std::ranges::replace(out, '/', '\\');
		while (!out.empty() && (out.front() == '\\' || out.front() == ' ')) {
			out.erase(out.begin());
		}
		// TESModel paths are stored relative to meshes\ but some records include it.
		if (FormUtils::ToLower(out).starts_with("meshes\\")) {
			out.erase(0, 7);
		}
		return out;
	}

	std::string MeshVariantResolver::SanitizeModSlug(std::string_view a_modName)
	{
		std::string out;
		out.reserve(a_modName.size());
		for (const char ch : a_modName) {
			const auto uch = static_cast<unsigned char>(ch);
			if (std::isalnum(uch) || ch == '-' || ch == '_' || ch == '.') {
				out.push_back(ch);
			} else if (ch == ' ') {
				out.push_back('_');
			}
			// Everything else (including non-ASCII) is dropped to keep the path
			// inside the engine's single-byte asset path handling.
		}
		while (!out.empty() && (out.back() == '.' || out.back() == '_')) {
			out.pop_back();
		}
		if (out.empty()) {
			out = "mod";
		}
		if (out.size() > 48) {
			out.resize(48);
		}
		return out;
	}

	std::string MeshVariantResolver::MakeSourceSlug(
		std::string_view a_modName,
		bool             a_isFromBsa,
		std::string_view a_bsaName)
	{
		if (!a_isFromBsa) {
			return SanitizeModSlug(a_modName);
		}
		auto modPart = SanitizeModSlug(a_modName);
		if (modPart.size() > 28) {
			modPart.resize(28);
		}
		auto bsaPart = SanitizeModSlug(StripExtensionIgnoreCase(a_bsaName, ".bsa"));
		if (bsaPart.size() > 28) {
			bsaPart.resize(28);
		}
		return std::format("{}__bsa_{}", modPart, bsaPart);
	}

	std::string MeshVariantResolver::FormatSourceSpec(const MeshVariant& a_variant)
	{
		auto stripPipe = [](std::string_view sv) {
			std::string s{ sv };
			std::ranges::replace(s, '|', '_');
			return s;
		};
		if (a_variant.isFromBsa && !a_variant.bsaName.empty()) {
			return std::format("bsa:{}@{}", stripPipe(a_variant.bsaName), stripPipe(a_variant.modName));
		}
		return stripPipe(a_variant.modName);
	}

	std::string MeshVariantResolver::MakeVariantModelPath(std::string_view a_modName, std::string_view a_modelPath)
	{
		return std::format("{}\\{}\\{}", kVariantRoot, SanitizeModSlug(a_modName), NormalizeModelPath(a_modelPath));
	}

	std::string MeshVariantResolver::MakePermanentModelPath(const MeshVariant& a_variant)
	{
		return std::format("{}\\{}\\{}",
			kVariantRoot,
			MakeSourceSlug(a_variant.modName, a_variant.isFromBsa, a_variant.bsaName),
			NormalizeModelPath(a_variant.originalModel));
	}

	std::string MeshVariantResolver::MakePreviewModelPath(const MeshVariant& a_variant)
	{
		return std::format("{}\\{}\\{}\\{}",
			kVariantRoot,
			kPreviewSubdir,
			MakeSourceSlug(a_variant.modName, a_variant.isFromBsa, a_variant.bsaName),
			NormalizeModelPath(a_variant.originalModel));
	}

	std::vector<MeshVariant> MeshVariantResolver::Resolve(std::string_view a_modelPath) const
	{
		std::vector<MeshVariant> out;

		const auto model = NormalizeModelPath(a_modelPath);
		if (model.empty()) {
			return out;
		}

		// A variant we materialized earlier (either permanent Krypton\<slug>\...
		// or temporary Krypton\_preview\<slug>\...) must resolve the underlying
		// original model's overwrite chain rather than treating itself as original.
		const auto lowerModel = FormUtils::ToLower(model);
		if (lowerModel.starts_with(FormUtils::ToLower(std::string(kVariantRoot)) + "\\")) {
			const auto firstSep = model.find('\\');
			const auto secondSep = model.find('\\', firstSep + 1);
			if (secondSep == std::string::npos) {
				return out;
			}
			const auto secondSeg = lowerModel.substr(firstSep + 1, secondSep - firstSep - 1);
			if (secondSeg == kPreviewSubdir) {
				const auto thirdSep = model.find('\\', secondSep + 1);
				if (thirdSep == std::string::npos) {
					return out;
				}
				return Resolve(model.substr(thirdSep + 1));
			}
			return Resolve(model.substr(secondSep + 1));
		}

		const auto* index = MO2::ModIndex::GetSingleton();
		if (!index->IsReady()) {
			return out;
		}

		const auto providers = index->FindProviders(std::format("meshes\\{}", model));
		out.reserve(providers.size());
		for (const auto& p : providers) {
			MeshVariant v;
			v.modName = p.modName;
			v.realPath = p.realPath;
			v.originalModel = model;
			v.priority = p.priority;
			v.isWinner = p.isWinner;
			v.fileSize = p.fileSize;
			v.isFromBsa = p.isFromBsa;
			v.bsaName = p.bsaName;
			v.bsaRank = p.bsaRank;
			v.bsaLocation = p.bsaLocation;
			// Non-winners default to their temporary preview path until explicitly saved.
			v.modelPath = p.isWinner ? model : MakePreviewModelPath(v);
			out.push_back(std::move(v));
		}
		return out;
	}

	bool MeshVariantResolver::Materialize(MeshVariant& a_variant, bool a_forPreview, std::string& a_outError) const
	{
		a_outError.clear();

		if (a_variant.isWinner) {
			a_variant.modelPath = a_variant.originalModel;
			a_variant.materialized = true;
			return true;
		}
		if (!a_variant.isFromBsa && a_variant.realPath.empty()) {
			a_outError = "variant has no loose source file";
			return false;
		}
		if (a_variant.isFromBsa && a_variant.bsaLocation.archivePath.empty()) {
			a_outError = "variant has no BSA source archive";
			return false;
		}

		std::string target;
		if (a_forPreview) {
			target = NormalizeModelPath(MakePreviewModelPath(a_variant));
		} else {
			target = NormalizeModelPath(a_variant.modelPath.empty() ?
											MakePermanentModelPath(a_variant) :
											a_variant.modelPath);
			// Ensure permanent materialization never writes under _preview.
			const auto lowerT = FormUtils::ToLower(target);
			if (lowerT.starts_with(FormUtils::ToLower(std::string(kVariantRoot)) + "\\" + std::string(kPreviewSubdir) + "\\")) {
				target = NormalizeModelPath(MakePermanentModelPath(a_variant));
			}
		}
		a_variant.modelPath = target;

		const auto key = FormUtils::ToLower(target);
		const auto destination = VirtualDataDir() / "meshes" / std::filesystem::path(target);
		const auto& sourceTimePath = a_variant.isFromBsa ? a_variant.bsaLocation.archivePath : a_variant.realPath;
		std::error_code ec;

		if (std::filesystem::exists(destination, ec)) {
			const auto dstSize = std::filesystem::file_size(destination, ec);
			const auto srcTime = std::filesystem::last_write_time(sourceTimePath, ec);
			const auto dstTime = std::filesystem::last_write_time(destination, ec);
			if (!ec && dstSize > 0 && dstTime >= srcTime) {
				std::scoped_lock lock(mutex_);
				materialized_[key] = true;
				a_variant.materialized = true;
				return true;
			}
		}

		const auto writeTo = [&](const std::filesystem::path& a_to) {
			if (a_variant.isFromBsa) {
				return BsaIndex::ExtractToFile(a_variant.bsaLocation, a_to, a_outError);
			}
			if (!Building::Output::MakeFolder(a_to.parent_path(), a_outError)) {
				return false;
			}
			std::error_code wec;
			std::filesystem::copy_file(a_variant.realPath, a_to, std::filesystem::copy_options::overwrite_existing, wec);
			if (wec) {
				a_outError = std::format("cannot copy '{}' -> '{}': {}", FormUtils::PathToUtf8(a_variant.realPath), FormUtils::PathToUtf8(a_to), wec.message());
			}
			return !wec;
		};

		// The lasting copy first, by its real path in the place of Krypton's data: it does not depend on where MO2 puts
		// a new file, and it stays when another mod is replaced. Data shows it from the next start.
		std::filesystem::path keep;
		if (const auto place = Core::DataPlace::Get(); !a_forPreview && place.canChoose && place.state != Core::DataPlace::State::Old && Core::DataPlace::CanWrite()) {
			keep = place.root / "meshes" / std::filesystem::path(target);
			if (!writeTo(keep)) {
				logger::warn("[MeshVariantResolver] No copy of '{}' in the place of Krypton's data: {}", target, a_outError);
				keep.clear();
			}
		}

		// The game must see the file in Data at once, which is wherever MO2 puts it.
		if (!writeTo(destination)) {
			const auto& from = a_variant.isFromBsa ? a_variant.bsaName : a_variant.modName;
			if (keep.empty()) {
				logger::error("[MeshVariantResolver] '{}' from '{}': {}", target, from, a_outError);
			} else {
				a_outError += "; the copy is ready and works from the next game start";
				logger::warn("[MeshVariantResolver] '{}' from '{}': {}", target, from, a_outError);
			}
			return false;
		}
		a_outError.clear();

		{
			std::scoped_lock lock(mutex_);
			materialized_[key] = true;
		}
		a_variant.materialized = true;

		// The one in Data was only for this session: it goes at the next start (DropSessionCopies).
		if (!keep.empty()) {
			if (const auto real = Building::Output::RealPath(destination); !real.empty() && std::filesystem::exists(keep, ec) && !std::filesystem::equivalent(real, keep, ec)) {
				std::ofstream(Core::DataPlace::SettingsDir() / kSessionList, std::ios::binary | std::ios::app) << FormUtils::PathToUtf8(real) << '\t' << FormUtils::PathToUtf8(keep) << '\n';
			}
		}

		logger::info("[MeshVariantResolver] Materialized ({}) '{}' from {} '{}' -> 'meshes\\{}' ({} bytes).",
			a_forPreview ? "PREVIEW" : "PERMANENT",
			a_variant.originalModel,
			a_variant.isFromBsa ? std::format("BSA [{}]", a_variant.bsaName) : "mod",
			a_variant.modName,
			target,
			a_variant.fileSize);
		return true;
	}

	std::size_t MeshVariantResolver::CleanupPreviewFiles(const std::unordered_set<std::string>& a_keepLowerModelPaths)
	{
		const auto      meshesRoot = VirtualDataDir() / "meshes";
		const auto      previewRoot = meshesRoot / kVariantRoot / kPreviewSubdir;
		std::error_code ec;
		if (!std::filesystem::exists(previewRoot, ec)) {
			return 0;
		}

		std::vector<std::filesystem::path> filesToDelete;
		std::vector<std::filesystem::path> dirs;
		std::size_t                        keptCount = 0;

		for (const auto& entry : std::filesystem::recursive_directory_iterator(
				 previewRoot, std::filesystem::directory_options::skip_permission_denied, ec)) {
			if (ec) {
				break;
			}
			if (entry.is_directory(ec)) {
				dirs.push_back(entry.path());
				continue;
			}
			if (!entry.is_regular_file(ec)) {
				continue;
			}

			const auto relNorm = ModelKeyOf(entry.path(), meshesRoot);
			if (a_keepLowerModelPaths.contains(relNorm) || !IsBelow(relNorm, std::string(kPreviewSubdir) + "\\")) {
				++keptCount;
				continue;
			}
			filesToDelete.push_back(entry.path());
		}

		std::size_t   removed = 0;
		std::uintmax_t freedBytes = 0;
		for (const auto& f : filesToDelete) {
			const auto sz = std::filesystem::file_size(f, ec);
			ec.clear();
			if (std::filesystem::remove(f, ec)) {
				++removed;
				freedBytes += sz;
			} else {
				logger::warn("[MeshVariantResolver] Failed to remove preview file '{}': {}",
					FormUtils::PathToUtf8(f), ec.message());
			}
		}

		// Clear removed paths out of the in-memory cache as well.
		{
			auto* self = GetSingleton();
			std::scoped_lock lock(self->mutex_);
			std::erase_if(self->materialized_, [&](const auto& kv) {
				const std::string previewPrefix = FormUtils::ToLower(std::format("{}\\{}\\", kVariantRoot, kPreviewSubdir));
				return kv.first.starts_with(previewPrefix) && !a_keepLowerModelPaths.contains(kv.first);
			});
		}

		std::ranges::sort(dirs, [](const auto& a, const auto& b) {
			return a.native().size() > b.native().size();
		});
		for (const auto& d : dirs) {
			if (std::filesystem::is_empty(d, ec)) {
				std::filesystem::remove(d, ec);
			}
		}
		if (std::filesystem::is_empty(previewRoot, ec)) {
			std::filesystem::remove(previewRoot, ec);
		}

		if (removed > 0 || keptCount > 0) {
			logger::info("[MeshVariantResolver] Cleaned up {} preview NIF(s) ({:.1f} KB), kept {} active.",
				removed, static_cast<double>(freedBytes) / 1024.0, keptCount);
		}
		return removed;
	}

	std::vector<MeshVariantResolver::Orphan> MeshVariantResolver::FindOrphans(const std::unordered_set<std::string>& a_keepLowerModelPaths)
	{
		if (!Runtime::ModelSwapEngine::GetSingleton()->RulesKnown()) {
			logger::warn("[MeshVariantResolver] The model rules were not read: no model copy counts as unused.");
			return {};
		}
		auto keep = a_keepLowerModelPaths;
		keep.merge(Runtime::ModelSwapEngine::GetSingleton()->UsedModelPaths());
		keep.merge(Building::PlacementStore::GetSingleton()->HeldModels());  // of projects that are switched off
		keep.merge(History::EditHistory::GetSingleton()->UsedModels());  // Undo and Redo bring rules back, not files
		const auto          meshesRoot = VirtualDataDir() / "meshes";
		const auto          own = meshesRoot / kVariantRoot;
		std::vector<Orphan> out;
		std::error_code     ec;
		if (!std::filesystem::exists(own, ec)) {
			return out;
		}

		// Krypton's own places, as real folders.
		const auto fold = [](const std::filesystem::path& a_p) {
			std::error_code fec;
			auto            s = FormUtils::ToLower(FormUtils::PathToUtf8(std::filesystem::absolute(a_p, fec).lexically_normal().make_preferred()));
			while (!s.empty() && s.back() == '\\') {
				s.pop_back();
			}
			return s;
		};
		std::vector<std::string> places;
		for (const auto& root : { Core::DataPlace::Root(), Building::Output::RootFor(Building::Output::Place::Overwrite) }) {
			if (const auto real = Building::Output::RealPath(root); !real.empty()) {
				places.push_back(fold(real / "meshes" / kVariantRoot) + "\\");
			}
		}

		// Copies made for this session alone: they go by themselves at the next start.
		std::unordered_set<std::string> session;
		{
			std::ifstream in(Core::DataPlace::SettingsDir() / kSessionList, std::ios::binary);
			for (std::string line; std::getline(in, line);) {
				if (const auto made = line.substr(0, line.find('\t')); !made.empty()) {
					session.insert(fold(std::filesystem::path{ std::u8string(made.begin(), made.end()) }));
				}
			}
		}

		const auto skipped = [&](const std::string& a_rel) {
			for (const auto& sub : { std::string(kPreviewSubdir), std::string("_templates") }) {
				if (a_rel.starts_with(FormUtils::ToLower(std::format("{}\\{}\\", kVariantRoot, sub)))) {
					return true;
				}
			}
			return false;
		};
		for (std::filesystem::recursive_directory_iterator it(own, std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
			std::error_code fec;
			if (!it->is_regular_file(fec)) {
				continue;
			}
			const auto rel = ModelKeyOf(it->path(), meshesRoot);
			if (!IsBelow(rel, "") || skipped(rel) || keep.contains(rel)) {
				continue;
			}
			Orphan o;
			o.key = rel;
			o.real = Building::Output::RealPath(it->path());
			o.size = std::filesystem::file_size(it->path(), fec);
			const auto where = o.real.empty() ? std::string{} : fold(o.real);
			if (session.contains(where)) {
				continue;
			}
			for (const auto& p : places) {
				if (where.starts_with(p)) {
					// Asked again by the place it really lies in: both ways must say that no rule needs it.
					o.ours = !keep.contains(FormUtils::ToLower(std::string(kVariantRoot)) + "\\" + where.substr(p.size()));
					break;
				}
			}
			if (o.real.empty()) {
				o.real = it->path();
			}
			out.push_back(std::move(o));
		}
		return out;
	}

	std::size_t MeshVariantResolver::CleanupOrphanedPermanentFiles(
		const std::unordered_set<std::string>& a_keepLowerModelPaths,
		std::uintmax_t*                        a_outFreedBytes,
		const std::unordered_set<std::string>* a_only)
	{
		std::size_t     removed = 0, left = 0;
		std::uintmax_t  freed = 0;
		std::error_code ec;
		for (const auto& o : FindOrphans(a_keepLowerModelPaths)) {
			if (a_only && !a_only->contains(o.key)) {
				continue;
			}
			if (!o.ours) {
				++left;
				continue;
			}
			if (std::filesystem::remove(o.real, ec) && !ec) {
				++removed;
				freed += o.size;
				logger::info("[MeshVariantResolver] Deleted unused model copy '{}' ({} bytes).", FormUtils::PathToUtf8(o.real), o.size);
				// Empty folders above it, up to meshes\Krypton.
				for (auto dir = o.real.parent_path(); !FormUtils::IEquals(FormUtils::PathToUtf8(dir.filename()), kVariantRoot) && std::filesystem::is_empty(dir, ec) && !ec; dir = dir.parent_path()) {
					if (!std::filesystem::remove(dir, ec)) {
						break;
					}
				}
			} else {
				logger::warn("[MeshVariantResolver] Could not delete unused model copy '{}': {}", FormUtils::PathToUtf8(o.real), ec.message());
			}
		}
		if (a_outFreedBytes) {
			*a_outFreedBytes = freed;
		}
		if (removed + left > 0) {
			logger::info("[MeshVariantResolver] Unused model copies: {} deleted ({:.1f} KB), {} in other mods left alone.", removed, static_cast<double>(freed) / 1024.0, left);
		}
		return removed;
	}

	std::size_t MeshVariantResolver::GetMaterializedCount() const
	{
		std::scoped_lock lock(mutex_);
		return materialized_.size();
	}
}
