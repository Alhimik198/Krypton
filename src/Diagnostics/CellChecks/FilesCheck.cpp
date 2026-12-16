#include "Diagnostics/AssetCheck.h"
#include "Diagnostics/CellChecks.h"
#include "Utils/FormUtils.h"

namespace Krypton::Diagnostics::CellChecks
{
	using UI::Tr;
	using UI::TrF;
	using UI::TrN;

	void Files(const CellScan& a_scan, CellReport& a_report)
	{
		std::unordered_set<std::string> reported;  // each missing file once
		std::size_t                     added = 0;
		auto add = [&](Issue a_issue) {
			if (added < kMaxIssuesPerCheck) {
				a_report.issues.push_back(std::move(a_issue));
				++added;
			}
		};

		for (const auto& r : a_scan.refs) {
			if (!r.active || !r.base || added >= kMaxIssuesPerCheck) {
				continue;
			}
			if (const auto model = FormUtils::GetModelPath(r.base); !model.empty()) {
				const auto key = NormalizeAssetPath(model, "meshes");
				if (!AssetExists(key, "meshes") && reported.insert(key).second) {
					add(MakeIssue(r, Severity::Critical, TrN("Missing model"), key, Tr("The game cannot find this model file.")));
				}
			}
			if (!r.ref->Get3D()) {
				continue;
			}
			for (const auto& part : Runtime::MaterialOverrideEngine::InspectSubMeshes(r.ref)) {
				auto checkTexture = [&](const std::string& a_path) {
					const auto key = NormalizeAssetPath(a_path, "textures");
					if (!AssetExists(key, "textures") && reported.insert(key).second) {
						add(MakeIssue(r, Severity::Critical, TrN("Missing texture"), key,
							TrF("Part \"{}\" uses a texture the game cannot find.", part.name)));
					}
				};
				for (const auto& tex : part.textures) {
					if (!tex.empty()) {
						checkTexture(tex);
					}
				}
				if (!part.effectTexture.empty()) {
					checkTexture(part.effectTexture);
				}
				for (auto& problem : ShaderSetupProblems(part)) {
					add(MakeIssue(r, Severity::Warning, TrN("Shader setup"), part.name, std::move(problem)));
				}
			}
		}
	}
}
