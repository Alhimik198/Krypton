#include "Diagnostics/CellAudit.h"
#include "KryptonVersion.h"
#include "Runtime/EffectCommon.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

namespace Krypton::Diagnostics
{
	bool CellAudit::Export(std::filesystem::path& a_outJson, std::filesystem::path& a_outTxt, std::string& a_outError) const
	{
		const auto rep = Latest();
		if (!rep || !rep->ran) {
			a_outError = UI::Tr("Check the cell first.");
			return false;
		}
		try {
			const auto      dir = Runtime::GetKryptonSettingsDir() / "Audits";
			std::error_code ec;
			std::filesystem::create_directories(dir, ec);
			const auto stamp = FormUtils::FormatFilenameTimestampNow();
			a_outJson = dir / std::format("cell_audit_{}.json", stamp);
			a_outTxt = dir / std::format("cell_audit_{}.txt", stamp);

			nlohmann::json j;
			j["krypton"] = KRYPTON_VERSION_STRING;
			j["time"] = rep->time;
			j["cell"] = rep->cellName;
			j["cellFormID"] = FormUtils::FormatHexFormID(rep->cellID);
			j["interior"] = rep->interior;
			j["refs"] = rep->refs;
			j["lights"] = rep->lights;
			j["doors"] = rep->doors;
			j["navMeshes"] = rep->navMeshes;
			j["navMeshTriangles"] = rep->navTris;
			j["truncated"] = rep->truncated;
			j["cellOverrideChain"] = rep->cellChain;
			auto& issues = j["issues"] = nlohmann::json::array();
			for (const auto& i : rep->issues) {
				issues.push_back({ { "severity", SeverityName(i.severity) }, { "category", i.category },
					{ "formID", FormUtils::FormatHexFormID(i.ref) }, { "name", i.refName }, { "plugin", i.plugin },
					{ "path", i.path }, { "detail", i.detail } });
			}
			auto& plugins = j["plugins"] = nlohmann::json::array();
			for (const auto& p : rep->plugins) {
				plugins.push_back({ { "plugin", p.plugin }, { "refs", p.refs }, { "editsCell", p.editsCell } });
			}
			std::ofstream(a_outJson, std::ios::trunc) << j.dump(2);

			std::ofstream txt(a_outTxt, std::ios::trunc);
			txt << std::format("Krypton cell check — {} ({}) — {}\n", rep->cellName, FormUtils::FormatHexFormID(rep->cellID), rep->time);
			txt << std::format("References: {}{} | Lights: {} | Load doors: {} | NavMeshes: {} ({} triangles)\n",
				rep->refs, rep->truncated ? "+" : "", rep->lights, rep->doors, rep->navMeshes, rep->navTris);
			txt << std::string(72, '=') << "\n";
			for (const auto& i : rep->issues) {
				txt << std::format("[{}] [{}] {} ({}) [{}] {}{}\n", SeverityName(i.severity), i.category, i.refName,
					FormUtils::FormatHexFormID(i.ref), i.plugin, i.path.empty() ? "" : i.path + " — ", i.detail);
			}
			txt << "\nPlugins (references in the scanned cells):\n";
			for (const auto& p : rep->plugins) {
				txt << std::format("  {:5}  {}{}\n", p.refs, p.plugin, p.editsCell ? "  (edits the cell record)" : "");
			}
			return true;
		} catch (const std::exception& e) {
			a_outError = e.what();
			return false;
		}
	}
}
