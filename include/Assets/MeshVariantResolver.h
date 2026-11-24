#pragma once

#include "MO2/ModIndex.h"

namespace Krypton::Assets
{
	// One asset-level alternative of a model, i.e. one mod folder or BSA archive that ships
	// this very NIF path. The list of these IS the overwrite chain of the build.
	struct MeshVariant
	{
		std::string           modName;
		std::filesystem::path realPath;       // Absolute source on disk (loose file or .bsa archive)
		std::string           modelPath;      // TESModel-relative path to feed SetModel()
		std::string           originalModel;  // TESModel-relative path of the winning asset
		int                   priority{ 0 };
		bool                  isWinner{ false };   // Currently served by the VFS
		bool                  materialized{ false };
		std::uintmax_t        fileSize{ 0 };

		bool            isFromBsa{ false };
		std::string     bsaName;
		int             bsaRank{ 0 };
		BsaFileLocation bsaLocation{};
	};

	// Builds the overwrite chain for a model path (both loose files and BSAs) and makes
	// non-winner variants loadable by copying/extracting them either to temporary
	// `Data\meshes\Krypton\_preview\<slug>\...` (for live previewing) or permanent
	// `Data\meshes\Krypton\<slug>\...` (on Save).
	class MeshVariantResolver
	{
	public:
		static MeshVariantResolver* GetSingleton();

		// a_modelPath is TESModel-relative ("Plants\\TreeAspen01.nif").
		std::vector<MeshVariant> Resolve(std::string_view a_modelPath) const;

		// Materializes the variant for preview (`a_forPreview = true`) or permanent save (`false`).
		// Fills in a_variant.modelPath / materialized. Returns false with a reason on failure.
		bool Materialize(MeshVariant& a_variant, bool a_forPreview, std::string& a_outError) const;
		bool Materialize(MeshVariant& a_variant, std::string& a_outError) const
		{
			return Materialize(a_variant, true, a_outError);
		}

		// Removes unconfirmed `_preview` files whose normalized TESModel-relative lowercase path
		// is not in `a_keepLowerModelPaths`. Also prunes empty folders under `_preview`.
		static std::size_t CleanupPreviewFiles(
			const std::unordered_set<std::string>& a_keepLowerModelPaths = {});

		// Removes permanent files under `Data\meshes\Krypton` (excluding `_preview` and `_templates`)
		// whose normalized lowercase TESModel-relative path is not in `a_keepLowerModelPaths`.
		static std::size_t CleanupOrphanedPermanentFiles(
			const std::unordered_set<std::string>& a_keepLowerModelPaths,
			std::uintmax_t*                        a_outFreedBytes = nullptr);

		static std::string SanitizeModSlug(std::string_view a_modName);
		static std::string NormalizeModelPath(std::string_view a_modelPath);
		static std::string FormatSourceSpec(const MeshVariant& a_variant);
		static std::string MakeSourceSlug(std::string_view a_modName, bool a_isFromBsa, std::string_view a_bsaName);

		// Permanent: "Krypton\\<slug>\\<model>"
		static std::string MakeVariantModelPath(std::string_view a_modName, std::string_view a_modelPath);
		static std::string MakePermanentModelPath(const MeshVariant& a_variant);
		// Temporary preview: "Krypton\\_preview\\<slug>\\<model>"
		static std::string MakePreviewModelPath(const MeshVariant& a_variant);

		std::size_t GetMaterializedCount() const;

	private:
		MeshVariantResolver() = default;

		mutable std::mutex                           mutex_;
		mutable std::unordered_map<std::string, bool> materialized_;  // lowercase target model path
	};
}
