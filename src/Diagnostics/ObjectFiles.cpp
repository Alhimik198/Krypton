#include "Diagnostics/ObjectFiles.h"
#include "Utils/FormUtils.h"

namespace Krypton::Diagnostics
{
	using UI::Tr;
	using UI::TrF;
	using UI::TrN;

	namespace
	{
		void AddPart(std::string& a_list, std::string_view a_part)
		{
			if (a_list.find(a_part) != std::string::npos) {
				return;
			}
			if (!a_list.empty()) {
				a_list += ", ";
			}
			a_list += a_part;
		}
	}

	ObjectFiles CheckObjectFiles(RE::TESObjectREFR* a_ref)
	{
		ObjectFiles out;
		if (!a_ref) {
			return out;
		}
		out.valid = true;
		const auto  refName = FormUtils::GetDisplayName(a_ref);
		const auto  plugin = FormUtils::GetPluginName(a_ref);
		const auto* base = a_ref->GetBaseObject();

		auto issue = [&](Severity a_sev, const char* a_cat, std::string a_path, std::string a_detail) {
			out.issues.push_back({ a_sev, a_cat, a_ref->GetFormID(), refName, plugin, std::move(a_path), std::move(a_detail) });
		};

		// Model.
		if (const auto model = base ? FormUtils::GetModelPath(base) : std::string{}; !model.empty()) {
			FileRow row;
			row.path = NormalizeAssetPath(model, "meshes");
			row.kind = TrN("Model");
			row.exists = AssetExists(row.path, "meshes");
			row.providers = FindProviders(row.path, "meshes");
			if (!row.exists) {
				issue(Severity::Critical, TrN("Missing model"), row.path, Tr("The game cannot find this model file."));
			}
			out.rows.push_back(std::move(row));
		}

		// Textures of every part, one row per file (parts sharing a texture are listed together).
		std::vector<std::pair<std::size_t, FileRow>> textures;  // (slot, row) for sorting
		auto addTexture = [&](std::size_t a_slot, const std::string& a_path, const std::string& a_part) {
			const auto key = NormalizeAssetPath(a_path, "textures");
			for (auto& [slot, row] : textures) {
				if (row.path == key) {
					AddPart(row.parts, a_part);
					return;
				}
			}
			FileRow row;
			row.path = key;
			row.kind = a_slot < Runtime::kTextureSlots ? Runtime::TexSlot::Label(a_slot) : TrN("Effect texture");
			row.parts = a_part;
			row.exists = AssetExists(key, "textures");
			row.providers = FindProviders(key, "textures");
			if (!row.exists) {
				issue(Severity::Critical, TrN("Missing texture"), key, TrF("Part \"{}\" uses a texture the game cannot find.", a_part));
			}
			textures.emplace_back(a_slot, std::move(row));
		};

		for (const auto& part : Runtime::MaterialOverrideEngine::InspectSubMeshes(a_ref)) {
			for (std::size_t s = 0; s < Runtime::kTextureSlots; ++s) {
				if (!part.textures[s].empty()) {
					addTexture(s, part.textures[s], part.name);
				}
			}
			if (!part.effectTexture.empty()) {
				addTexture(Runtime::kTextureSlots, part.effectTexture, part.name);
			}
			for (auto& problem : ShaderSetupProblems(part)) {
				issue(Severity::Warning, TrN("Shader setup"), part.name, std::move(problem));
			}
		}
		std::ranges::stable_sort(textures, {}, &std::pair<std::size_t, FileRow>::first);
		for (auto& [slot, row] : textures) {
			out.rows.push_back(std::move(row));
		}
		std::ranges::stable_sort(out.issues, std::greater{}, &Issue::severity);
		return out;
	}
}
