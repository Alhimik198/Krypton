#include "Diagnostics/AssetCheck.h"
#include "Assets/BsaIndex.h"
#include "MO2/LooseIndex.h"
#include "MO2/ModIndex.h"
#include "UI/Localization.h"
#include "Utils/FormUtils.h"

namespace Krypton::Diagnostics
{
	using UI::Tr;
	using UI::TrF;
	using UI::TrN;

	namespace
	{
		std::mutex                            g_cacheMutex;
		std::unordered_map<std::string, bool> g_exists;
	}

	const char* SeverityName(Severity a_severity)
	{
		switch (a_severity) {
		case Severity::Critical: return TrN("Critical");
		case Severity::Warning: return TrN("Warning");
		default: return TrN("Info");
		}
	}

	std::string NormalizeAssetPath(std::string_view a_path, std::string_view a_root)
	{
		std::string p = MO2::LooseIndex::NormalizeKey(a_path);
		if (p.empty() || a_root.empty()) {
			return p;
		}
		static constexpr std::string_view kRoots[] = { "meshes\\", "textures\\", "materials\\", "sound\\", "scripts\\" };
		for (const auto root : kRoots) {
			if (p.starts_with(root)) {
				return p;
			}
		}
		return std::string(a_root) + "\\" + p;
	}

	bool AssetExists(std::string_view a_path, std::string_view a_root)
	{
		const auto key = NormalizeAssetPath(a_path, a_root);
		if (key.empty()) {
			return true;
		}
		{
			std::scoped_lock lock(g_cacheMutex);
			if (const auto it = g_exists.find(key); it != g_exists.end()) {
				return it->second;
			}
		}
		bool exists = MO2::LooseIndex::GetSingleton()->Contains(key) ||
		              !Assets::BsaIndex::GetSingleton()->FindProviders(key).empty();
		if (!exists) {
			RE::BSResourceNiBinaryStream stream(key);  // BSAs the index does not cover (textures), loose files
			exists = stream.good();
		}
		std::scoped_lock lock(g_cacheMutex);
		if (g_exists.size() > 32768) {
			g_exists.clear();
		}
		g_exists.emplace(key, exists);
		return exists;
	}

	void ClearAssetCache()
	{
		std::scoped_lock lock(g_cacheMutex);
		g_exists.clear();
	}

	std::vector<Provider> FindProviders(std::string_view a_path, std::string_view a_root)
	{
		std::vector<Provider> out;
		auto* index = MO2::ModIndex::GetSingleton();
		// Without the loose index a lookup probes every mod folder on disk (tens of ms per file).
		if (!index->IsReady() || !MO2::LooseIndex::GetSingleton()->IsReady()) {
			return out;
		}
		for (const auto& p : index->FindProviders(NormalizeAssetPath(a_path, a_root))) {
			out.push_back({ p.isFromBsa ? std::format("{} ({})", p.modName, p.bsaName) : p.modName, p.isWinner, p.isFromBsa });
		}
		return out;
	}

	std::vector<std::string> ShaderSetupProblems(const Runtime::SubMeshInfo& a_part)
	{
		using F = RE::BSShaderMaterial::Feature;
		namespace S = Runtime::TexSlot;
		std::vector<std::string> out;
		if (a_part.shaderKind != "Lighting" || a_part.pbr) {
			return out;
		}
		const auto& t = a_part.textures;
		if (t[S::kColor].empty()) {
			out.push_back(Tr("No color texture."));
		}
		switch (static_cast<F>(a_part.feature)) {
		case F::kParallax:
		case F::kParallaxOcc:
			if (t[S::kHeight].empty()) out.push_back(Tr("Parallax shader without a height map."));
			break;
		case F::kMultilayerParallax:
			if (t[S::kLayer].empty() && t[S::kHeight].empty()) out.push_back(Tr("Multilayer shader without its inner layer or height map."));
			break;
		case F::kEnvironmentMap:
			if (t[S::kCube].empty()) out.push_back(Tr("Reflection shader without a cube map."));
			break;
		case F::kGlowMap:
			if (t[S::kGlow].empty()) out.push_back(Tr("Glow shader without a glow map."));
			break;
		default:
			break;
		}
		return out;
	}
}
